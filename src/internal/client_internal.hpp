// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// AudD::Internal definition. Sub-clients pull this in to access the
// shared HTTP plumbing.

#ifndef AUDD_INTERNAL_CLIENT_INTERNAL_HPP
#define AUDD_INTERNAL_CLIENT_INTERNAL_HPP

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

#include <audd/client.hpp>
#include "internal/http_client.hpp"
#include "internal/retry.hpp"

namespace audd {

struct AudD::Internal {
    ClientConfig                                config;
    std::unique_ptr<internal::HttpClient>       standard_http;
    std::unique_ptr<internal::HttpClient>       enterprise_http;
    mutable std::mutex                          token_mutex;
    std::string                                 api_token;

    // For stored plays, airplay reports and the custom catalog: where to ask,
    // how long to wait for an answer (the API gives up after 1 minute for plays,
    // and after 2 for a report; it can take a minute to answer about a custom
    // catalog, and for an upload, sending the file counts, too), and the clock.
    // The tests set their own.
    std::string                                             api_base = "https://api.audd.io";
    std::chrono::milliseconds                               plays_timeout{std::chrono::seconds(90)};
    std::chrono::milliseconds                               report_timeout{std::chrono::seconds(150)};
    std::chrono::milliseconds                               catalog_timeout{std::chrono::seconds(90)};
    std::chrono::milliseconds                               upload_timeout{std::chrono::seconds(300)};
    std::function<std::chrono::system_clock::time_point()>  now = std::chrono::system_clock::now;

    // POSTs default to RetryGate::PreUploadOnly: a POST is assumed to be
    // metered or mutating unless the call site says otherwise, so a failure
    // after the body may have reached the server is never retried.
    // Idempotent read endpoints served over POST (getStreams, getCallbackUrl)
    // pass RetryGate::AllConnectionErrors to keep full retry.
    nlohmann::json post_form(const std::string& url, internal::FormFields fields,
                             internal::RetryGate gate = internal::RetryGate::PreUploadOnly);
    // post sends a request to `path` and returns the answer, whatever its status
    // is. `timeout` is for each attempt; a longer standard_timeout counts
    // instead.
    internal::HttpResponse post(const std::string& path, const internal::FormFields& fields,
                                std::chrono::milliseconds timeout, internal::RetryGate gate,
                                int max_attempts);
    nlohmann::json get(const std::string& url,
                       const std::map<std::string, std::string>& params);

    void emit_event(AudDEvent::Kind kind,
                    const std::string& method,
                    const std::string& url,
                    const std::string& request_id,
                    int http_status,
                    std::chrono::milliseconds elapsed,
                    int error_code);
};

namespace internal {

// decode_or_throw returns the parsed body of a `status: success` response,
// or throws the matching typed error. A code-51 warning on a successful
// response (a top-level `warning` object, or an `error` block next to a
// usable result) is passed to on_deprecation.
nlohmann::json decode_or_throw(HttpResponse& resp,
                               const std::function<void(const std::string&)>& on_deprecation,
                               bool custom_catalog_context = false);

} // namespace internal

} // namespace audd

#endif // AUDD_INTERNAL_CLIENT_INTERNAL_HPP
