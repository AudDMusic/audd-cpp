// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_CLIENT_HPP
#define AUDD_CLIENT_HPP

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <audd/advanced.hpp>
#include <audd/custom_catalog.hpp>
#include <audd/recognition.hpp>
#include <audd/source.hpp>
#include <audd/streams.hpp>

namespace audd {

// AudDEvent is emitted by the SDK request lifecycle when an on_event hook is
// registered. Frozen plain-data; never carries the api_token or request body
// bytes.
struct AudDEvent {
    enum class Kind { Request, Response, Exception };
    Kind                      kind        = Kind::Request;
    std::string               method;       // AudD method name, e.g. "recognize", "addStream"
    std::string               url;
    std::string               request_id;   // X-Request-Id header value, if present
    int                       http_status = 0; // 0 for request/exception kinds
    std::chrono::milliseconds elapsed{0};
    int                       error_code  = 0;
};

// ClientConfig bundles the optional knobs accepted by AudD's constructor.
// Defaults: 3 attempts, 500ms backoff, 60s standard / 1h enterprise
// timeouts, deprecation-warning logged via std::cerr. A request for stored
// plays or about your custom catalog always has at least 90s, one for an
// airplay report 150s, and an upload to your custom catalog 5 minutes, because
// the API can take that long.
struct ClientConfig {
    std::chrono::milliseconds standard_timeout   {std::chrono::seconds(60)};
    std::chrono::milliseconds enterprise_timeout {std::chrono::hours(1)};
    int                       max_attempts   = 3;
    std::chrono::milliseconds backoff_factor {std::chrono::milliseconds(500)};

    // on_deprecation is called with the server's message when a successful
    // response carries a code-51 warning (a deprecated or unknown parameter,
    // such as a typo in return_metadata). Default writes to std::cerr.
    std::function<void(const std::string&)> on_deprecation;
    // on_event is called for every API-call lifecycle event (request /
    // response / exception). Off by default.
    std::function<void(const AudDEvent&)>   on_event;
};

// AudD is the top-level SDK client.
//
// Construct with a token string (or empty to fall through to the
// AUDD_API_TOKEN env var). Sub-clients (streams(), custom_catalog(),
// advanced()) share state with the parent; the parent owns them.
//
// Thread-safe: the AudD client and its sub-clients are safe for concurrent
// use across threads.
class AudD {
public:
    // Construct with token only.
    explicit AudD(const std::string& token = "");
    // Construct with token + config.
    AudD(const std::string& token, ClientConfig config);

    ~AudD();
    AudD(const AudD&) = delete;
    AudD& operator=(const AudD&) = delete;
    AudD(AudD&&) = delete;
    AudD& operator=(AudD&&) = delete;

    // strict construction: throws AudDMissingApiTokenError if no token is
    // supplied and AUDD_API_TOKEN is unset. Returns a unique_ptr so the
    // result is movable (AudD itself is non-movable due to internal mutex
    // state).
    static std::unique_ptr<AudD> strict(const std::string& token = "");
    static std::unique_ptr<AudD> strict(const std::string& token, ClientConfig config);

    // api_token returns the in-effect token (after any rotation).
    std::string api_token() const;

    // set_api_token atomically swaps the token used for subsequent
    // requests. In-flight requests continue with the old token. Throws on
    // empty new token.
    void set_api_token(const std::string& new_token);

    // recognize sends `source` to the standard recognize endpoint and
    // returns the typed result. Returns std::nullopt when the server
    // returns status=success with result=null (no match).
    //
    // `source` accepts:
    //   - std::string: an HTTP(S) URL or an existing file path
    //   - SourceUrl / SourceFilePath / SourceBytes: explicit forms
    //   - std::filesystem::path: an existing file
    std::optional<RecognitionResult>
    recognize(const Source& source, const RecognizeOptions& opts = {});
    template <typename Path, if_path<Path> = 0>
    std::optional<RecognitionResult>
    recognize(const Path& file, const RecognizeOptions& opts = {}) {
        return recognize(Source{utf8_path(file)}, opts);
    }

    // The `_async` methods run on a background thread that borrows this
    // client. Keep the AudD object alive until every future they return has
    // completed (via .get() / .wait()); destroying the client with futures
    // still pending is undefined behavior.
    std::future<std::optional<RecognitionResult>>
    recognize_async(Source source, RecognizeOptions opts = {});
    template <typename Path, if_path<Path> = 0>
    std::future<std::optional<RecognitionResult>>
    recognize_async(const Path& file, RecognizeOptions opts = {}) {
        return recognize_async(Source{utf8_path(file)}, std::move(opts));
    }

    // recognize_enterprise sends `source` to the enterprise endpoint and
    // returns the matches across all chunks. Empty vector when no matches.
    std::vector<EnterpriseMatch>
    recognize_enterprise(const Source& source, const EnterpriseOptions& opts = {});
    template <typename Path, if_path<Path> = 0>
    std::vector<EnterpriseMatch>
    recognize_enterprise(const Path& file, const EnterpriseOptions& opts = {}) {
        return recognize_enterprise(Source{utf8_path(file)}, opts);
    }

    std::future<std::vector<EnterpriseMatch>>
    recognize_enterprise_async(Source source, EnterpriseOptions opts = {});
    template <typename Path, if_path<Path> = 0>
    std::future<std::vector<EnterpriseMatch>>
    recognize_enterprise_async(const Path& file, EnterpriseOptions opts = {}) {
        return recognize_enterprise_async(Source{utf8_path(file)}, std::move(opts));
    }

    // Sub-clients. Lazily constructed; all share state with the parent.
    StreamsClient&       streams();
    CustomCatalogClient& custom_catalog();
    AdvancedClient&      advanced();

    // Internal accessors used by sub-clients. Not part of the public API.
    struct Internal;
    Internal* internal() noexcept { return internal_.get(); }

private:
    std::unique_ptr<Internal>                internal_;
    std::unique_ptr<StreamsClient>           streams_;
    std::unique_ptr<CustomCatalogClient>     custom_catalog_;
    std::unique_ptr<AdvancedClient>          advanced_;
    mutable std::mutex                       sub_clients_mutex_;
};

} // namespace audd

#endif // AUDD_CLIENT_HPP
