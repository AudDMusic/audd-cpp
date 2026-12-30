// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_CALLBACK_HPP
#define AUDD_CALLBACK_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <audd/recognition.hpp>

namespace audd {

// StreamCallbackSong is one song in a StreamCallbackMatch.
struct StreamCallbackSong {
    int         score = 0;
    std::string artist;
    std::string title;
    std::string album;
    std::string release_date;
    std::string label;
    std::string song_link;
    std::string isrc;
    std::string upc;
    std::optional<std::int64_t> audio_id; // a song from your custom catalog

    std::optional<AppleMusicMetadata> apple_music;
    std::optional<SpotifyMetadata>    spotify;
    std::optional<DeezerMetadata>     deezer;
    std::optional<NapsterMetadata>    napster; // Deprecated: always empty, Napster has shut down.
    std::vector<MusicBrainzEntry>     musicbrainz;

    std::map<std::string, nlohmann::json> extras;
};

// StreamCallbackMatch is one play of a song, from a stream callback or
// longpoll. `song` is the top match; `alternatives` can have other candidates
// for the same play, sometimes with a different artist or title.
struct StreamCallbackMatch {
    std::int64_t radio_id    = 0;
    std::string  timestamp;
    int          play_length = 0;

    StreamCallbackSong              song;
    std::vector<StreamCallbackSong> alternatives;

    std::map<std::string, nlohmann::json> extras;
    std::string                           raw_response;
};

// StreamCallbackNotification is the lifecycle-event variant of a stream
// callback (e.g. "stream stopped", "can't connect").
struct StreamCallbackNotification {
    std::int64_t        radio_id = 0;
    std::optional<bool> stream_running;
    int                 notification_code = 0;
    std::string         notification_message;
    int                 time = 0; // outer `time` field (not nested under `notification`)

    std::map<std::string, nlohmann::json> extras;
    std::string                           raw_response;
};

// CallbackEvent is the typed result of parse_callback / handle_callback:
// exactly one of (match, notification). std::variant<...> guarantees
// exhaustive handling at the call site.
using CallbackEvent = std::variant<StreamCallbackMatch, StreamCallbackNotification>;

// parse_callback parses an AudD callback POST body into a typed event: a
// match when it carries a `result`, a notification when it carries a
// `notification`.
//
// Throws AudDSerializationError when the body is neither. Answer 200 OK to
// every POST on the callback path anyway, and log such a body: a callback that
// gets another status is put in a queue and sent again.
CallbackEvent parse_callback(const std::string& body);

// parse_callback overload that accepts raw bytes (e.g. from a frame buffer).
CallbackEvent parse_callback(const char* data, std::size_t length);

// handle_callback reads a callback POST body from a string and parses it.
// Convenience overload for callers integrating with their own HTTP server.
//
// For a cpp-httplib server example, see examples/streams_callback_handler.cpp.
inline CallbackEvent handle_callback(const std::string& body) {
    return parse_callback(body);
}

// Convenience predicates / accessors for the CallbackEvent variant.
inline bool is_match(const CallbackEvent& e) noexcept {
    return std::holds_alternative<StreamCallbackMatch>(e);
}
inline bool is_notification(const CallbackEvent& e) noexcept {
    return std::holds_alternative<StreamCallbackNotification>(e);
}
inline const StreamCallbackMatch* match_or_null(const CallbackEvent& e) noexcept {
    return std::get_if<StreamCallbackMatch>(&e);
}
inline const StreamCallbackNotification* notification_or_null(const CallbackEvent& e) noexcept {
    return std::get_if<StreamCallbackNotification>(&e);
}

} // namespace audd

#endif // AUDD_CALLBACK_HPP
