// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include "internal/http_client.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>

#include <curl/curl.h>

#include <audd/error.hpp>
#include <audd/version.hpp>
#include "internal/file.hpp"

namespace audd::internal {

namespace {

std::atomic<bool> g_initialized{false};
std::mutex g_init_mutex;

// Used when a client is built with a zero or negative timeout; matches
// ClientConfig::standard_timeout's default.
constexpr long kDefaultTimeoutMs = 60L * 1000L;

// curl progress callback: a non-zero return makes libcurl stop the transfer
// with CURLE_ABORTED_BY_CALLBACK. libcurl calls it about once a second while
// the request waits for the server, so a set flag stops a held request
// promptly.
int abort_when_flag_set(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* flag = static_cast<const std::atomic<bool>*>(clientp);
    return (flag && flag->load()) ? 1 : 0;
}

// RAII wrappers over libcurl's C handles, so every code path — success,
// early return, or thrown exception — releases each resource exactly once.
struct CurlEasyDeleter {
    void operator()(CURL* c) const noexcept { if (c) curl_easy_cleanup(c); }
};
struct CurlMimeDeleter {
    void operator()(curl_mime* m) const noexcept { if (m) curl_mime_free(m); }
};
struct CurlSlistDeleter {
    void operator()(struct curl_slist* s) const noexcept { if (s) curl_slist_free_all(s); }
};
using CurlEasyPtr  = std::unique_ptr<CURL, CurlEasyDeleter>;
using CurlMimePtr  = std::unique_ptr<curl_mime, CurlMimeDeleter>;
using CurlSlistPtr = std::unique_ptr<struct curl_slist, CurlSlistDeleter>;

// curl write callback — appends data into the std::string passed via userp.
std::size_t write_to_string(char* ptr, std::size_t size, std::size_t nmemb, void* userp) {
    auto* out = static_cast<std::string*>(userp);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

// curl header callback — captures X-Request-Id (case-insensitive).
std::size_t capture_request_id(char* buffer, std::size_t size, std::size_t nitems, void* userp) {
    auto* out = static_cast<std::string*>(userp);
    const std::size_t total = size * nitems;
    constexpr const char* kHeader = "x-request-id:";
    constexpr std::size_t kHeaderLen = 13;
    if (total > kHeaderLen) {
        std::string lower(buffer, std::min(total, kHeaderLen));
        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower.compare(0, kHeaderLen, kHeader) == 0) {
            std::string val(buffer + kHeaderLen, total - kHeaderLen);
            // trim leading whitespace, trailing CRLF
            std::size_t b = val.find_first_not_of(" \t");
            std::size_t e = val.find_last_not_of(" \t\r\n");
            if (b != std::string::npos && e != std::string::npos && e >= b) {
                *out = val.substr(b, e - b + 1);
            }
        }
    }
    return total;
}

// url-encode a single string (using curl_easy_escape).
std::string url_encode(CURL* curl, const std::string& s) {
    char* enc = curl_easy_escape(curl, s.c_str(), static_cast<int>(s.size()));
    if (!enc) return s;
    std::string out(enc);
    curl_free(enc);
    return out;
}

// build a query string from a map. Returns "k=v&..." (no leading "?").
std::string build_query(CURL* curl, const std::map<std::string, std::string>& params) {
    std::string out;
    for (const auto& kv : params) {
        if (!out.empty()) out.push_back('&');
        out += url_encode(curl, kv.first);
        out.push_back('=');
        out += url_encode(curl, kv.second);
    }
    return out;
}

#ifdef _WIN32
// curl_mime_filedata() looks a name up in the system's code page, so on Windows
// the file is opened and read here.
std::size_t read_file(char* buffer, std::size_t size, std::size_t count, void* file) {
    auto* fp = static_cast<std::FILE*>(file);
    const std::size_t got = std::fread(buffer, 1, size * count, fp);
    return got == 0 && std::ferror(fp) != 0 ? CURL_READFUNC_ABORT : got;
}
int seek_file(void* file, curl_off_t offset, int origin) {
    return _fseeki64(static_cast<std::FILE*>(file), offset, origin) == 0 ? CURL_SEEKFUNC_OK
                                                                         : CURL_SEEKFUNC_CANTSEEK;
}
void close_file(void* file) { std::fclose(static_cast<std::FILE*>(file)); }

bool attach_file(curl_mimepart* part, const std::string& path) {
    std::FILE* file = open_file(path);
    if (!file) return false;
    const bool seekable = _fseeki64(file, 0, SEEK_END) == 0;
    const curl_off_t size = seekable ? static_cast<curl_off_t>(_ftelli64(file)) : -1;
    if (seekable) _fseeki64(file, 0, SEEK_SET);
    if (curl_mime_data_cb(part, size, read_file, seekable ? seek_file : nullptr, close_file, file) == CURLE_OK) {
        return true;
    }
    std::fclose(file);
    return false;
}
#else
bool attach_file(curl_mimepart* part, const std::string& path) {
    return curl_mime_filedata(part, path.c_str()) == CURLE_OK;
}
#endif

// probe the easy handle after a failed curl_easy_perform and classify the
// failure via failure_is_pre_upload (see http_client.hpp).
bool perform_failed_before_upload(CURL* curl, CURLcode rc) noexcept {
    long long uploaded = 0;
#if LIBCURL_VERSION_NUM >= 0x073700 // 7.55.0: CURLINFO_SIZE_UPLOAD_T
    curl_off_t uploaded_t = 0;
    if (curl_easy_getinfo(curl, CURLINFO_SIZE_UPLOAD_T, &uploaded_t) == CURLE_OK) {
        uploaded = static_cast<long long>(uploaded_t);
    }
#else
    double uploaded_d = 0.0;
    if (curl_easy_getinfo(curl, CURLINFO_SIZE_UPLOAD, &uploaded_d) == CURLE_OK) {
        uploaded = static_cast<long long>(uploaded_d);
    }
#endif
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    return failure_is_pre_upload(static_cast<int>(rc), uploaded,
                                 static_cast<int>(status));
}

} // anonymous

bool failure_is_pre_upload(int curl_code,
                           long long uploaded_body_bytes,
                           int http_status) noexcept {
    switch (static_cast<CURLcode>(curl_code)) {
        // These can only occur before the transfer starts — the request body
        // was never sent, so a retry cannot double-submit metered work.
        case CURLE_UNSUPPORTED_PROTOCOL:
        case CURLE_URL_MALFORMAT:
        case CURLE_COULDNT_RESOLVE_PROXY:
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_CONNECT:
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_PEER_FAILED_VERIFICATION:
        case CURLE_SSL_CIPHER:
        case CURLE_SSL_CACERT_BADFILE:
        case CURLE_INTERFACE_FAILED:
            return true;
        default:
            // Ambiguous codes — CURLE_OPERATION_TIMEDOUT in particular can
            // fire either while connecting or while waiting for the response
            // after a completed upload. Only classify as pre-upload when the
            // probes prove nothing was sent: zero request-body bytes handed
            // to the transport and no HTTP status line received.
            return uploaded_body_bytes == 0 && http_status == 0;
    }
}

void global_init() {
    if (g_initialized.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_init_mutex);
    if (g_initialized.load(std::memory_order_relaxed)) return;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        throw AudDConnectionError("curl_global_init failed", /*failed_before_upload=*/true);
    }
    g_initialized.store(true, std::memory_order_release);
}

std::string HttpClient::user_agent() {
    return std::string("audd-cpp/") + audd::version();
}

HttpClient::HttpClient(std::string token, std::chrono::milliseconds timeout)
    : api_token_(std::move(token)), timeout_(timeout) {
    global_init();
}

HttpClient::~HttpClient() = default;

void HttpClient::set_api_token(const std::string& new_token) {
    std::lock_guard<std::mutex> lk(token_mutex_);
    api_token_ = new_token;
}

std::string HttpClient::api_token() const {
    std::lock_guard<std::mutex> lk(token_mutex_);
    return api_token_;
}

HttpResponse HttpClient::post_form(const std::string& url, FormFields fields) {
    // Inject api_token if not already present.
    {
        std::lock_guard<std::mutex> lk(token_mutex_);
        if (!api_token_.empty() && fields.data.find("api_token") == fields.data.end()) {
            fields.data["api_token"] = api_token_;
        }
    }

    CurlEasyPtr curl(curl_easy_init());
    if (!curl) throw AudDConnectionError("curl_easy_init failed", /*failed_before_upload=*/true);

    HttpResponse resp;
    std::string body;
    std::string request_id;
    CurlMimePtr mime;
    std::string urlencoded;
    CurlSlistPtr headers;
    std::string ua = user_agent();

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, ua.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_to_string);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, capture_request_id);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &request_id);

    long timeout_ms = static_cast<long>(timeout_.count());
    if (timeout_ms <= 0) timeout_ms = kDefaultTimeoutMs;
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 30L * 1000L);

    if (fields.file.has_value()) {
        // multipart upload
        mime.reset(curl_mime_init(curl.get()));
        for (const auto& kv : fields.data) {
            curl_mimepart* part = curl_mime_addpart(mime.get());
            curl_mime_name(part, kv.first.c_str());
            curl_mime_data(part, kv.second.c_str(), CURL_ZERO_TERMINATED);
        }
        curl_mimepart* filepart = curl_mime_addpart(mime.get());
        curl_mime_name(filepart, "file");
        curl_mime_filename(filepart, fields.file->name.c_str());
        if (!fields.file->content_type.empty()) {
            curl_mime_type(filepart, fields.file->content_type.c_str());
        }
        if (fields.file->is_path()) {
            if (!attach_file(filepart, fields.file->path)) {
                throw AudDConnectionError("failed to attach file: " + fields.file->path,
                                          /*failed_before_upload=*/true);
            }
        } else {
            curl_mime_data(filepart,
                           reinterpret_cast<const char*>(fields.file->bytes.data()),
                           fields.file->bytes.size());
        }
        curl_easy_setopt(curl.get(), CURLOPT_MIMEPOST, mime.get());
    } else {
        urlencoded = build_query(curl.get(), fields.data);
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, urlencoded.c_str());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(urlencoded.size()));
        headers.reset(curl_slist_append(nullptr, "Content-Type: application/x-www-form-urlencoded"));
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    }

    CURLcode rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) {
        throw AudDConnectionError(curl_easy_strerror(rc),
                                  perform_failed_before_upload(curl.get(), rc));
    }

    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    resp.http_status = static_cast<int>(status);
    resp.raw_body = std::move(body);
    resp.request_id = std::move(request_id);
    try {
        resp.json_body = nlohmann::json::parse(resp.raw_body);
    } catch (const std::exception&) {
        // leave json_body as null
    }

    return resp;
}

HttpResponse HttpClient::get(const std::string& url,
                             const std::map<std::string, std::string>& params) {
    return get(url, params, GetOptions{});
}

HttpResponse HttpClient::get(const std::string& url,
                             const std::map<std::string, std::string>& params,
                             const GetOptions& opts) {
    auto with_token = params;
    if (opts.send_token) {
        std::lock_guard<std::mutex> lk(token_mutex_);
        if (!api_token_.empty() && with_token.find("api_token") == with_token.end()) {
            with_token["api_token"] = api_token_;
        }
    }

    CurlEasyPtr curl(curl_easy_init());
    if (!curl) throw AudDConnectionError("curl_easy_init failed", /*failed_before_upload=*/true);

    HttpResponse resp;
    std::string body;
    std::string request_id;
    std::string ua = user_agent();

    std::string full_url = url;
    std::string q = build_query(curl.get(), with_token);
    if (!q.empty()) {
        full_url += (full_url.find('?') == std::string::npos ? '?' : '&');
        full_url += q;
    }

    curl_easy_setopt(curl.get(), CURLOPT_URL, full_url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, ua.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_to_string);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, capture_request_id);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &request_id);
    long timeout_ms = static_cast<long>(
        (opts.timeout.count() > 0 ? opts.timeout : timeout_).count());
    if (timeout_ms <= 0) timeout_ms = kDefaultTimeoutMs;
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 30L * 1000L);
    if (opts.abort) {
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, abort_when_flag_set);
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, opts.abort);
        curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    }

    CURLcode rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) {
        throw AudDConnectionError(curl_easy_strerror(rc),
                                  perform_failed_before_upload(curl.get(), rc));
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    resp.http_status = static_cast<int>(status);
    resp.raw_body = std::move(body);
    resp.request_id = std::move(request_id);
    try {
        resp.json_body = nlohmann::json::parse(resp.raw_body);
    } catch (const std::exception&) {
        // leave null
    }
    return resp;
}

} // namespace audd::internal
