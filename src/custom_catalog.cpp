// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <audd/custom_catalog.hpp>

#include <cstdint>
#include <future>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <audd/client.hpp>
#include <audd/error.hpp>

#include "internal/client_internal.hpp"
#include "internal/http_client.hpp"
#include "internal/json_parse.hpp"
#include "internal/source_fields.hpp"

namespace audd {

namespace {

nlohmann::json decode(AudD::Internal& client, internal::HttpResponse resp) {
    return internal::decode_or_throw(resp, client.config.on_deprecation, /*custom_catalog_context=*/true);
}

} // anonymous

void CustomCatalogClient::add(std::int64_t audio_id, const Source& source) {
    auto& client = *parent_->internal();
    auto fields = internal::prepare_source(source)();
    fields.data["audio_id"] = std::to_string(audio_id);
    // Sent once and never retried automatically: any failure, including a
    // connect error, propagates on the first attempt. The caller checks the
    // error before sending it again (an upload to an audio_id that already
    // holds a song replaces it).
    decode(client, client.post("/upload/", fields, client.upload_timeout,
                               internal::RetryGate::PreUploadOnly, /*max_attempts=*/1));
}

std::future<void> CustomCatalogClient::add_async(std::int64_t audio_id, Source source) {
    return std::async(std::launch::async, [this, audio_id, source = std::move(source)]() {
        this->add(audio_id, source);
    });
}

std::vector<CatalogSong> CustomCatalogClient::list() {
    auto& client = *parent_->internal();
    // It only reads, so it's safe to retry any transport failure.
    return internal::parse_catalog_body(
        decode(client, client.post("/list/", {}, client.catalog_timeout,
                                   internal::RetryGate::AllConnectionErrors, client.config.max_attempts)));
}

std::future<std::vector<CatalogSong>> CustomCatalogClient::list_async() {
    return std::async(std::launch::async, [this]() { return this->list(); });
}

void CustomCatalogClient::del(std::int64_t audio_id) {
    auto& client = *parent_->internal();
    decode(client, client.post("/delete/", {{{"audio_id", std::to_string(audio_id)}}, std::nullopt},
                               client.catalog_timeout, internal::RetryGate::PreUploadOnly,
                               client.config.max_attempts));
}

std::future<void> CustomCatalogClient::del_async(std::int64_t audio_id) {
    return std::async(std::launch::async, [this, audio_id]() { this->del(audio_id); });
}

} // namespace audd
