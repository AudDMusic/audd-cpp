// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_CUSTOM_CATALOG_HPP
#define AUDD_CUSTOM_CATALOG_HPP

#include <future>
#include <string>

#include <audd/source.hpp>

namespace audd {

class AudD; // forward

// CustomCatalogClient handles uploads to your private fingerprint catalog.
//
// **This is NOT how you submit audio for music recognition.** For
// recognition, use AudD::recognize (or AudD::recognize_enterprise to scan
// beyond the first 12 seconds of a file). This client manipulates your **private
// fingerprint catalog** so AudD's recognition can later identify *your own*
// tracks for *your account only*. Requires special access: contact
// api@audd.io if you need it enabled.
class CustomCatalogClient {
public:
    explicit CustomCatalogClient(AudD* parent) noexcept : parent_(parent) {}

    // add fingerprints `source` and stores it under the given audio_id slot.
    // Calling again with the same audio_id re-fingerprints that slot.
    // There is no public list/delete endpoint; track audio_id <-> song
    // mappings on your side.
    //
    // The upload is sent once and never retried automatically, whatever
    // ClientConfig::max_attempts says: check the error before sending it
    // again (an upload to an audio_id that already holds a song replaces it).
    //
    // **Reminder: this is NOT for music recognition.**
    void add(int audio_id, const Source& source);
    std::future<void> add_async(int audio_id, Source source);

    // The same with a std::filesystem::path.
    template <typename Path, if_path<Path> = 0>
    void add(int audio_id, const Path& file) {
        add(audio_id, Source{utf8_path(file)});
    }
    template <typename Path, if_path<Path> = 0>
    std::future<void> add_async(int audio_id, const Path& file) {
        return add_async(audio_id, Source{utf8_path(file)});
    }

private:
    AudD* parent_;
};

} // namespace audd

#endif // AUDD_CUSTOM_CATALOG_HPP
