// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <audd/callback.hpp>

#include <stdexcept>
#include <string>

#include <audd/error.hpp>
#include "internal/json_parse.hpp"

namespace audd {

namespace {

// Copying a parsed value recurses, so without a limit a small body with very
// deep nesting would exhaust the stack, which can be as small as 512 KB in a
// thread. Real callbacks stay far below this limit.
constexpr int kMaxNesting = 100;

bool check_nesting(int depth, nlohmann::json::parse_event_t, nlohmann::json&) {
    if (depth > kMaxNesting) throw std::length_error("nested too deeply");
    return true;
}

} // anonymous

CallbackEvent parse_callback(const std::string& body) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(body, check_nesting);
    } catch (const std::exception& e) {
        throw AudDSerializationError(
            std::string("callback body is not valid JSON: ") + e.what(),
            body);
    }
    if (!j.is_object()) {
        throw AudDSerializationError("callback body is not a JSON object", body);
    }
    auto notif_it = j.find("notification");
    if (notif_it != j.end() && notif_it->is_object()) {
        int outer_time = 0;
        auto t_it = j.find("time");
        if (t_it != j.end()) {
            outer_time = internal::fit_int(internal::coerce_int(*t_it)).value_or(0);
        }
        return internal::parse_stream_callback_notification(*notif_it, outer_time, body);
    }
    auto result_it = j.find("result");
    if (result_it != j.end() && result_it->is_object()) {
        return internal::parse_stream_callback_match(*result_it, body);
    }
    throw AudDSerializationError("callback body has neither result nor notification", body);
}

CallbackEvent parse_callback(const char* data, std::size_t length) {
    return parse_callback(std::string(data, length));
}

} // namespace audd
