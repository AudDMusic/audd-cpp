// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_STREAMS_HPP
#define AUDD_STREAMS_HPP

#include <chrono>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <audd/longpoll.hpp>
#include <audd/plays.hpp>
#include <audd/recognition.hpp>

namespace audd {

class AudD; // forward

// SetCallbackUrlOptions controls AudD::Streams::set_callback_url.
struct SetCallbackUrlOptions {
    // return_metadata, if non-empty, is added as a `?return=<csv>` query
    // parameter on the callback URL. If the URL already has a `return`
    // param, set_callback_url throws rather than silently overwriting.
    std::vector<std::string> return_metadata;
    // extra_parameters carries arbitrary form fields the typed params don't
    // cover. Typed params (`url`) win on collision.
    std::map<std::string, std::string> extra_parameters;
};

// AddStreamRequest describes a stream to subscribe to.
struct AddStreamRequest {
    // url is the stream URL. Accepts direct stream URLs (DASH, Icecast,
    // HLS, m3u/m3u8) and shortcuts: twitch:<channel>, youtube:<video_id>,
    // youtube-ch:<channel_id>.
    std::string url;
    // radio_id is the integer ID you assign to this stream slot.
    int radio_id = 0;
    // callbacks: pass "before" to fire callbacks at song start (default is
    // at song end).
    std::string callbacks;
    // extra_parameters carries arbitrary form fields the typed params don't
    // cover. Typed params (`url`, `radio_id`, `callbacks`) win on collision.
    std::map<std::string, std::string> extra_parameters;
};

// StreamsClient handles stream-management methods. Reach via AudD::streams().
class StreamsClient {
public:
    explicit StreamsClient(AudD* parent) noexcept : parent_(parent) {}

    // set_callback_url tells AudD to POST recognition results for your
    // account to `url`. opts may add `?return=<csv>` to the callback URL.
    void set_callback_url(const std::string& url,
                          const SetCallbackUrlOptions& opts = {});
    std::future<void> set_callback_url_async(std::string url,
                                             SetCallbackUrlOptions opts = {});

    // get_callback_url returns the configured callback URL. When the account
    // has none, the server answers with error 19, thrown as an AudDApiError
    // with error_code 19.
    std::string get_callback_url();
    std::future<std::string> get_callback_url_async();

    // add subscribes the account to the given stream.
    void add(const AddStreamRequest& req);
    std::future<void> add_async(AddStreamRequest req);

    // set_url changes the stream URL for an existing radio_id.
    void set_url(int radio_id, const std::string& url);
    std::future<void> set_url_async(int radio_id, std::string url);

    // del removes a stream subscription.
    void del(int radio_id);
    std::future<void> del_async(int radio_id);

    // list returns all configured streams.
    std::vector<Stream> list();
    std::future<std::vector<Stream>> list_async();

    // plays goes through all the plays of your streams in a time range, one
    // after another. AudD stores the plays of all streams for 13 months, if the
    // account has a callback URL (the first ones are from December 19, 2026).
    //
    //     audd::StreamPlaysOptions opts;
    //     opts.radio_ids = {7};
    //     opts.from_time = start;
    //     opts.to_time   = end;
    //     for (const auto& play : client.streams().plays(opts)) {
    //         std::cout << play.timestamp << " " << play.song.title << "\n";
    //     }
    //
    // Nothing is sent before the loop begins; StreamPlays describes the rest.
    // Without options, you get the last 24 hours of all your streams. Throws
    // std::invalid_argument if radio_ids is empty, or if the range is longer
    // than 100 years.
    StreamPlays plays(const StreamPlaysOptions& opts = {});

    // plays_page returns one page of the plays, for example for a web page with
    // a "Next" button. plays() gets all the pages.
    StreamPlaysPage plays_page(const StreamPlaysPageOptions& opts = {});
    std::future<StreamPlaysPage> plays_page_async(StreamPlaysPageOptions opts = {});

    // report counts how often each song was played on your streams: the plays
    // that started at from_time or later, and before to_time. The range can be
    // at most 93 days long.
    std::vector<StreamReportRow> report(std::chrono::system_clock::time_point from_time,
                                        std::chrono::system_clock::time_point to_time,
                                        const StreamReportOptions& opts = {});
    std::future<std::vector<StreamReportRow>>
    report_async(std::chrono::system_clock::time_point from_time,
                 std::chrono::system_clock::time_point to_time,
                 StreamReportOptions opts = {});

    // report_file gets the rows of report() as a CSV or Excel file: `format` is
    // "csv" or "xlsx".
    //
    //     auto file = client.streams().report_file(start, end, "xlsx");
    //     std::ofstream(file.filename, std::ios::binary) << file.content;
    StreamReportFile report_file(std::chrono::system_clock::time_point from_time,
                                 std::chrono::system_clock::time_point to_time,
                                 const std::string& format,
                                 const StreamReportOptions& opts = {});
    std::future<StreamReportFile>
    report_file_async(std::chrono::system_clock::time_point from_time,
                      std::chrono::system_clock::time_point to_time,
                      std::string format,
                      StreamReportOptions opts = {});

    // derive_longpoll_category computes the 9-char longpoll category locally
    // for the parent client's token + radio_id. No network call.
    std::string derive_longpoll_category(int radio_id) const;

    // longpoll starts a long-poll subscription. Returns a LongpollPoll
    // whose three streams (matches / notifications / errors) are filled by
    // a background thread; LongpollPoll describes the responses, retries and
    // stopping. The poll's requests carry no api_token.
    //
    // On entry, runs a preflight get_callback_url() unless
    // opts.skip_callback_check is set or this client has no api_token:
    // catches the common silent-failure mode where no callback URL is
    // configured, by throwing an AudDInvalidRequestError that says how to
    // set one.
    LongpollPoll longpoll(const std::string& category,
                          const LongpollOptions& opts = {});

    // longpoll(int radio_id, ...) is the one-step entry point for the common
    // case where the caller has both the api_token (held by this client) and
    // a radio_id. Derives the 9-char category locally, then delegates to the
    // category-string overload above. The string-form overload serves
    // tokenless consumers (e.g. a server hands a pre-derived category to a
    // desktop/mobile client without sharing the api_token).
    LongpollPoll longpoll(int radio_id,
                          const LongpollOptions& opts = {});

private:
    AudD* parent_;
};

} // namespace audd

#endif // AUDD_STREAMS_HPP
