// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <audd/custom_catalog.hpp>

#include <stdexcept>
#include <string>

#include <audd/client.hpp>
#include <audd/error.hpp>

#include "internal/client_internal.hpp"
#include "internal/http_client.hpp"
#include "internal/source_fields.hpp"

namespace audd {

namespace {
constexpr const char* kApiBase = "https://api.audd.io";
} // anonymous

void CustomCatalogClient::add(int audio_id, const Source& source) {
    auto reopen = internal::prepare_source(source);
    auto fields = reopen();
    fields.data["audio_id"] = std::to_string(audio_id);
    // Sent once and never retried automatically: any failure, including a
    // connect error, propagates on the first attempt. The caller checks the
    // error before sending it again (an upload to an audio_id that already
    // holds a song replaces it).
    parent_->internal()->post_form(std::string(kApiBase) + "/upload/", fields,
                                   /*custom_catalog_ctx*/ true,
                                   /*max_attempts*/ 1);
}

std::future<void> CustomCatalogClient::add_async(int audio_id, Source source) {
    return std::async(std::launch::async, [this, audio_id, source = std::move(source)]() {
        this->add(audio_id, source);
    });
}

} // namespace audd
