// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_CUSTOM_CATALOG_HPP
#define AUDD_CUSTOM_CATALOG_HPP

#include <cstdint>
#include <future>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <audd/source.hpp>

namespace audd {

class AudD; // forward

// CatalogSong is one song in your custom catalog.
struct CatalogSong {
    std::int64_t audio_id    = 0;
    std::int64_t duration_ms = 0; // how long the song is, in milliseconds

    std::map<std::string, nlohmann::json> extras;
    std::string                           raw_response;
};

// CustomCatalogClient manages the songs in your private fingerprint catalog.
//
// **This is NOT how you submit audio for music recognition.** For
// recognition, use AudD::recognize (or AudD::recognize_enterprise to scan
// beyond the first 12 seconds of a file). This client manipulates your **private
// fingerprint catalog** so AudD's recognition can identify *your own*
// tracks for *your account only*. Requires special access: contact
// api@audd.io if you need it enabled. With this access, recognize() searches
// your catalog instead of our music database.
class CustomCatalogClient {
public:
    explicit CustomCatalogClient(AudD* parent) noexcept : parent_(parent) {}

    // add stores `source` in your catalog under the given audio_id. Calling it
    // again with the same audio_id replaces the song. Track audio_id <-> song
    // mappings on your side: list() returns the IDs that are in the catalog, and
    // del() removes a song.
    //
    // The formats and the limits: https://docs.audd.io/upload_audio_endpoint
    //
    // The upload is sent once and never retried automatically, whatever
    // ClientConfig::max_attempts says: check the error before sending it
    // again (an upload to an audio_id that already holds a song replaces it).
    //
    // **Reminder: this is NOT for music recognition.**
    void add(std::int64_t audio_id, const Source& source);
    std::future<void> add_async(std::int64_t audio_id, Source source);

    // The same with a std::filesystem::path.
    template <typename Path, if_path<Path> = 0>
    void add(std::int64_t audio_id, const Path& file) {
        add(audio_id, Source{utf8_path(file)});
    }
    template <typename Path, if_path<Path> = 0>
    std::future<void> add_async(std::int64_t audio_id, const Path& file) {
        return add_async(audio_id, Source{utf8_path(file)});
    }

    // list returns all the songs in your catalog, sorted by their audio_id. A
    // song that's still being added isn't in the list yet.
    std::vector<CatalogSong> list();
    std::future<std::vector<CatalogSong>> list_async();

    // del removes a song from your catalog. It isn't recognized anymore after
    // that. If there's no song with this audio_id, that isn't an error.
    void del(std::int64_t audio_id);
    std::future<void> del_async(std::int64_t audio_id);

private:
    AudD* parent_;
};

} // namespace audd

#endif // AUDD_CUSTOM_CATALOG_HPP
