// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <audd/plays.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <audd/client.hpp>
#include <audd/error.hpp>
#include <audd/streams.hpp>

#include "internal/client_internal.hpp"
#include "internal/http_client.hpp"
#include "internal/json_parse.hpp"
#include "internal/retry.hpp"

namespace audd {

namespace {

using std::chrono::system_clock;
using Fields = std::map<std::string, std::string>;

// One request can ask for at most 92 days, so plays() splits a longer range
// into parts of 90 days. A rest of up to a day goes into the last part: on its
// own, "the last 5 seconds" would begin in the API's future if the clock here
// is a bit fast.
constexpr std::int64_t kDay      = 24 * 60 * 60;
constexpr std::int64_t kPart     = 90 * kDay;
constexpr std::int64_t kLastPart = 91 * kDay;
// A longer range is a mistake, for example time_point::max() as "no end".
constexpr std::int64_t kCentury = 36525 * kDay;

std::int64_t unix_seconds(system_clock::time_point time) {
    return std::chrono::floor<std::chrono::seconds>(time).time_since_epoch().count();
}

void set_time(Fields& f, const char* name, const std::optional<system_clock::time_point>& time) {
    if (time) f[name] = std::to_string(unix_seconds(*time));
}

void set_radio_ids(Fields& f, const std::optional<std::vector<std::int64_t>>& radio_ids) {
    if (!radio_ids) return;
    if (radio_ids->empty()) {
        throw std::invalid_argument("audd: radio_ids is empty; leave it out to ask for all of your streams");
    }
    std::string list;
    for (const std::int64_t id : *radio_ids) list += (list.empty() ? "" : ",") + std::to_string(id);
    f["radio_id"] = list;
}

// plays_requests returns the first request for each part of the time range, in
// the order of the plays.
std::vector<Fields> plays_requests(const StreamPlaysOptions& opts, system_clock::time_point now) {
    Fields last = opts.extra_parameters;
    set_radio_ids(last, opts.radio_ids);
    set_time(last, "to_time", opts.to_time);
    last["order"] = opts.order;
    last["limit"] = std::to_string(opts.page_size);

    std::vector<Fields> requests;
    if (opts.from_time) {
        std::int64_t from = unix_seconds(*opts.from_time);
        const std::int64_t to = unix_seconds(opts.to_time.value_or(now));
        if (to - from > kCentury) {
            throw std::invalid_argument("audd: from_time and to_time are more than 100 years apart; "
                                        "leave to_time out for \"until now\"");
        }
        for (; to - from > kLastPart; from += kPart) {
            Fields part = last;
            part["from_time"] = std::to_string(from);
            part["to_time"]   = std::to_string(from + kPart);
            requests.push_back(std::move(part));
        }
        last["from_time"] = std::to_string(from);
    }
    requests.push_back(std::move(last));
    if (opts.order == "desc") std::reverse(requests.begin(), requests.end());
    return requests;
}

Fields report_fields(system_clock::time_point from_time, system_clock::time_point to_time,
                     const StreamReportOptions& opts) {
    Fields f = opts.extra_parameters;
    set_radio_ids(f, opts.radio_ids);
    set_time(f, "from_time", from_time);
    set_time(f, "to_time", to_time);
    std::string list;
    for (const auto& word : opts.group_by) list += (list.empty() ? "" : ",") + word;
    if (!list.empty()) f["group_by"] = list;
    if (!opts.timezone.empty()) f["timezone"] = opts.timezone;
    return f;
}

// read sends a request for plays or a report. These only read, so it's safe to
// retry any transport failure. `timeout` is for each attempt; a longer
// standard_timeout counts instead.
internal::HttpResponse read(AudD::Internal& client, const char* path, const Fields& fields,
                            std::chrono::milliseconds timeout) {
    return internal::retry_on_connection_error(
        client.config.max_attempts, client.config.backoff_factor,
        [&] {
            return client.standard_http->post_form(client.api_base + path, {fields, std::nullopt},
                                                   std::max(timeout, client.config.standard_timeout));
        },
        internal::RetryGate::AllConnectionErrors);
}

StreamPlaysPage get_page(AudD::Internal& client, const Fields& fields) {
    auto resp = read(client, "/getStreamPlays/", fields, client.plays_timeout);
    return internal::parse_stream_plays_body(internal::decode_or_throw(resp, client.config.on_deprecation));
}

// media_type returns a Content-Type without its parameters, in lower case.
std::string media_type(const std::string& content_type) {
    std::string type = content_type.substr(0, content_type.find(';'));
    type.erase(type.find_last_not_of(" \t") + 1);
    for (auto& c : type) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return type;
}

// file_name returns the name in a Content-Disposition, "" if there's none. Only
// the name: a folder in it would be a surprise for somebody who saves the file.
std::string file_name(const std::string& content_disposition) {
    const std::string parameter = "filename=";
    const std::size_t at = content_disposition.find(parameter);
    if (at == std::string::npos) return "";
    std::string name = content_disposition.substr(at + parameter.size());
    if (!name.empty() && name.front() == '"') name.erase(0, 1);
    name = name.substr(0, name.find_first_of("\";"));
    name.erase(0, name.find_last_of("/\\") + 1);
    name.erase(0, name.find_first_not_of(". "));
    name.erase(name.find_last_not_of(". ") + 1);
    return name;
}

} // anonymous

// State is one pass through the plays.
struct StreamPlays::iterator::State {
    AudD::Internal*         client = nullptr;
    std::vector<Fields>     requests; // the next one for each part of the range that isn't done
    std::vector<StreamPlay> plays;    // of the current page
    std::size_t             index = 0;

    // next moves on to the next play. Returns false after the last one. If a
    // request fails, nothing changes.
    bool next() {
        if (index + 1 < plays.size()) {
            ++index;
            return true;
        }
        while (!requests.empty()) {
            StreamPlaysPage page = get_page(*client, requests.front());
            if (page.next_cursor.empty()) {
                requests.erase(requests.begin());
            } else {
                // The cursor stands for these. The API refuses other values next to it.
                for (const char* name : {"radio_id", "from_time", "to_time", "order"}) requests.front().erase(name);
                requests.front()["cursor"] = page.next_cursor;
            }
            if (!page.plays.empty()) {
                plays = std::move(page.plays);
                index = 0;
                return true;
            }
        }
        return false;
    }
};

StreamPlay& StreamPlays::iterator::operator*() const { return state_->plays[state_->index]; }

StreamPlays::iterator& StreamPlays::iterator::operator++() {
    if (!state_->next()) state_.reset();
    return *this;
}

StreamPlays::StreamPlays(AudD* client, const StreamPlaysOptions& options)
    : client_(client), options_(options) {}

StreamPlays::iterator StreamPlays::begin() const {
    iterator it;
    it.state_ = std::make_shared<iterator::State>();
    it.state_->client   = client_->internal();
    it.state_->requests = plays_requests(options_, client_->internal()->now());
    return ++it;
}

StreamPlays StreamsClient::plays(const StreamPlaysOptions& opts) {
    plays_requests(opts, parent_->internal()->now()); // throws if something is wrong with the options
    return StreamPlays(parent_, opts);
}

StreamPlaysPage StreamsClient::plays_page(const StreamPlaysPageOptions& opts) {
    Fields f = opts.extra_parameters;
    set_radio_ids(f, opts.radio_ids);
    set_time(f, "from_time", opts.from_time);
    set_time(f, "to_time", opts.to_time);
    if (!opts.order.empty())  f["order"]  = opts.order;
    if (opts.limit)           f["limit"]  = std::to_string(*opts.limit);
    if (!opts.cursor.empty()) f["cursor"] = opts.cursor;
    return get_page(*parent_->internal(), f);
}

std::future<StreamPlaysPage> StreamsClient::plays_page_async(StreamPlaysPageOptions opts) {
    return std::async(std::launch::async, [this, opts = std::move(opts)]() { return this->plays_page(opts); });
}

std::vector<StreamReportRow> StreamsClient::report(system_clock::time_point from_time,
                                                   system_clock::time_point to_time,
                                                   const StreamReportOptions& opts) {
    auto& client = *parent_->internal();
    auto resp = read(client, "/getStreamReport/", report_fields(from_time, to_time, opts), client.report_timeout);
    return internal::parse_stream_report_body(internal::decode_or_throw(resp, client.config.on_deprecation));
}

std::future<std::vector<StreamReportRow>> StreamsClient::report_async(system_clock::time_point from_time,
                                                                      system_clock::time_point to_time,
                                                                      StreamReportOptions opts) {
    return std::async(std::launch::async, [this, from_time, to_time, opts = std::move(opts)]() {
        return this->report(from_time, to_time, opts);
    });
}

StreamReportFile StreamsClient::report_file(system_clock::time_point from_time,
                                            system_clock::time_point to_time,
                                            const std::string& format,
                                            const StreamReportOptions& opts) {
    auto& client = *parent_->internal();
    Fields f = report_fields(from_time, to_time, opts);
    f["format"] = format;
    auto resp = read(client, "/getStreamReport/", f, client.report_timeout);
    const std::string type = media_type(resp.content_type);
    if (resp.http_status >= 400 || type.empty() || type == "application/json" || type == "text/html") {
        internal::decode_or_throw(resp, client.config.on_deprecation); // the errors of the API
        throw AudDSerializationError("expected a " + format + " file, got JSON", resp.raw_body);
    }
    const std::string name = file_name(resp.content_disposition);
    return {name.empty() ? "audd-airplay." + format : name, std::move(resp.raw_body)};
}

std::future<StreamReportFile> StreamsClient::report_file_async(system_clock::time_point from_time,
                                                               system_clock::time_point to_time,
                                                               std::string format,
                                                               StreamReportOptions opts) {
    return std::async(std::launch::async,
        [this, from_time, to_time, format = std::move(format), opts = std::move(opts)]() {
            return this->report_file(from_time, to_time, format, opts);
        });
}

} // namespace audd
