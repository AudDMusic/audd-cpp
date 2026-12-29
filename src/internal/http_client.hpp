// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Internal HTTP client wrapping libcurl. Not part of the public API.

#ifndef AUDD_INTERNAL_HTTP_CLIENT_HPP
#define AUDD_INTERNAL_HTTP_CLIENT_HPP

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

namespace audd::internal {

// FileField is a multipart-file upload field (name, content-type, content
// from path or memory).
struct FileField {
    std::string name;        // file display name
    std::string content_type;
    std::string path;        // either path...
    std::vector<std::uint8_t> bytes; // ...or bytes
    bool is_path() const noexcept { return !path.empty(); }
};

// FormFields aggregates a POST request: data fields + at most one file field.
// When `file` is set the request is sent as multipart/form-data; otherwise it
// is sent as application/x-www-form-urlencoded.
struct FormFields {
    std::map<std::string, std::string> data;
    std::optional<FileField>           file;
};

// HttpResponse is the raw HTTP-level response.
struct HttpResponse {
    int            http_status = 0;
    std::string    raw_body;
    nlohmann::json json_body;     // parsed body, null if non-JSON
    std::string    request_id;    // X-Request-Id header value
    std::string    content_type;        // Content-Type header value
    std::string    content_disposition; // Content-Disposition header value
};

// GetOptions adjusts a single HttpClient::get call.
struct GetOptions {
    // send_token=false leaves api_token out of the query string. The
    // longpoll endpoint is authorized by its category alone, so it is called
    // without the token.
    bool send_token = true;
    // timeout, when > 0, replaces the client's timeout for this request.
    std::chrono::milliseconds timeout{0};
    // abort, when set, is checked while the request is in flight (about once
    // a second while waiting for the server); once it reads true the request
    // stops and get() throws AudDConnectionError.
    const std::atomic<bool>* abort = nullptr;
};

// HttpClient is a thin wrapper around libcurl, hiding the C handle and
// exposing form/multipart POST + GET. Each request uses its own libcurl easy
// handle; the api_token is guarded by a mutex so it can be rotated safely
// while requests are in flight.
class HttpClient {
public:
    HttpClient(std::string api_token, std::chrono::milliseconds timeout);
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    void set_api_token(const std::string& new_token);
    std::string api_token() const;

    // post_form executes a multipart-or-urlencoded POST and returns the
    // response. Adds api_token to fields.data if not already set. timeout, when
    // > 0, replaces the client's timeout for this request.
    HttpResponse post_form(const std::string& url, FormFields fields,
                           std::chrono::milliseconds timeout = {});

    // get executes a GET with the given query params. Adds api_token to the
    // query unless it is already there or opts.send_token is false.
    HttpResponse get(const std::string& url,
                     const std::map<std::string, std::string>& params);
    HttpResponse get(const std::string& url,
                     const std::map<std::string, std::string>& params,
                     const GetOptions& opts);

    // user_agent is the User-Agent string used by every request.
    static std::string user_agent();

private:
    std::string                         api_token_;
    std::chrono::milliseconds           timeout_;
    mutable std::mutex                  token_mutex_;
};

// libcurl global init. Call once per process. Safe to call multiple times.
void global_init();

// failure_is_pre_upload classifies a failed transfer: returns true only when
// the failure is known to have happened before any byte of the request body
// was sent, so retrying cannot re-submit work the server may have already
// performed (and billed).
//
//   uploaded_body_bytes — CURLINFO_SIZE_UPLOAD_T at failure time
//   http_status         — CURLINFO_RESPONSE_CODE at failure time
//
// Pre-upload means: zero body bytes were handed to the transport AND no HTTP
// status line came back. The CURLcode doesn't tell: libcurl reports an answer
// that isn't HTTP as CURLE_UNSUPPORTED_PROTOCOL, and after a redirect, even
// CURLE_COULDNT_CONNECT comes when the first server has the body already.
bool failure_is_pre_upload(long long uploaded_body_bytes, int http_status) noexcept;

} // namespace audd::internal

#endif // AUDD_INTERNAL_HTTP_CLIENT_HPP
