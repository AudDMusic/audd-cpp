// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include "internal/json_parse.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <audd/error.hpp>

namespace audd::internal {

namespace {

// --- scalar coercion --------------------------------------------------------
//
// The AudD API is loosely typed: a field that is normally an int can arrive as
// a numeric string ("85"), a field that is normally a string can arrive as a
// number (123), and so on. The readers below coerce a wrong-typed *scalar*
// value to the expected type when it is convertible, and fall back to a caller-
// supplied default only when it is not (non-numeric string, object/array where
// a scalar was expected, etc.). Well-typed values take the fast path.
//
// Coercion policy:
//   string  <- number rendered without a trailing ".0" for integers; bool as
//              "true"/"false"; object/array -> default.
//   int     <- double truncated toward zero; full-string-validated numeric
//              string; bool -> 0/1; else, or if it doesn't fit, default.
//   double  <- int; full-string-validated numeric string; else default.
//   bool    <- number != 0; string via a strict case-insensitive, trimmed
//              whitelist ("true"/"1"/"yes"/"on" -> true;
//              "false"/"0"/"no"/"off"/"" -> false); any other string ->
//              default; else default.
//
// Numeric-string parsing is full-string strict after trimming and rejects
// non-decimal forms (nan, inf, 0x hex) so a stray "NaN" degrades to the
// default rather than a surprise value.

// trim_ascii returns `s` without leading/trailing ASCII whitespace.
std::string trim_ascii(const std::string& s) {
    std::size_t b = 0, e = s.size();
    auto is_ws = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
               c == '\f' || c == '\v';
    };
    while (b < e && is_ws(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && is_ws(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

// parse_full_int parses `s` as a base-10 integer, requiring the entire trimmed
// string to be consumed (no "12abc" partial parses, no hex, no nan/inf).
// std::from_chars is locale-independent and base-10-only, so it rejects
// "0x1A" and non-numeric junk naturally. Accepts a leading '+' (stripped
// before from_chars, which itself accepts only '-') and surrounding
// whitespace. Returns nullopt on failure.
std::optional<std::int64_t> parse_full_int(const std::string& s) {
    std::string t = trim_ascii(s);
    if (!t.empty() && t.front() == '+') t.erase(t.begin());
    if (t.empty()) return std::nullopt;
    std::int64_t v = 0;
    const char* first = t.data();
    const char* last  = t.data() + t.size();
    auto res = std::from_chars(first, last, v, 10);
    if (res.ec != std::errc{} || res.ptr != last) return std::nullopt;
    return v;
}

// parse_full_double parses `s` as a decimal double, requiring the entire
// trimmed string to be consumed and rejecting nan/inf and hex forms. std::stod
// accepts "nan", "inf", and "0x..." on many platforms, so guard against those
// explicitly. Accepts a leading +/- and surrounding whitespace. Returns
// nullopt on failure.
std::optional<double> parse_full_double(const std::string& s) {
    const std::string t = trim_ascii(s);
    if (t.empty()) return std::nullopt;
    // Reject hex ("0x1A": 'x') and alphabetic nan/inf spellings up front by
    // rejecting any letter other than a decimal exponent 'e'/'E'; std::stod
    // would otherwise accept them on many platforms.
    for (char c : t) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalpha(uc) && c != 'e' && c != 'E') return std::nullopt;
    }
    try {
        std::size_t consumed = 0;
        double v = std::stod(t, &consumed);
        if (consumed != t.size()) return std::nullopt; // trailing junk
        if (!std::isfinite(v)) return std::nullopt;     // nan/inf guard
        return v;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// num_to_string renders a JSON number as a string: integers without a decimal
// point ("85"), doubles naturally ("8.5").
std::string num_to_string(const nlohmann::json& v) {
    // is_number_integer() is true for unsigned numbers as well.
    if (v.is_number_unsigned()) return std::to_string(v.get<std::uint64_t>());
    if (v.is_number_integer())  return std::to_string(v.get<std::int64_t>());
    // Double. Integer-valued doubles render without a trailing ".0" ("85.0"
    // -> "85"); everything else uses nlohmann's shortest round-trippable form.
    double d = v.get<double>();
    if (std::isfinite(d) && d == std::trunc(d) &&
        d >= -9.2233720368547758e18 && d < 9.2233720368547758e18) {
        return std::to_string(static_cast<std::int64_t>(d));
    }
    return v.dump();
}

} // anonymous (parse primitives)

// --- public coercion entry points -------------------------------------------
// Exposed via json_parse.hpp so the readers below and the test suite can
// exercise the coercion policy directly.

std::optional<std::string> coerce_string(const nlohmann::json& v) {
    if (v.is_string())  return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? std::string("true")
                                             : std::string("false");
    if (v.is_number())  return num_to_string(v);
    return std::nullopt; // object / array / null
}

std::optional<std::int64_t> coerce_int(const nlohmann::json& v) {
    if (v.is_number_unsigned()) {
        const auto n = v.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(INT64_MAX)) return std::nullopt;
        return static_cast<std::int64_t>(n);
    }
    if (v.is_number_integer())  return v.get<std::int64_t>();
    if (v.is_number_float()) {
        const double d = v.get<double>();
        if (!(d >= -9.2233720368547758e18 && d < 9.2233720368547758e18)) return std::nullopt;
        return static_cast<std::int64_t>(d); // trunc toward 0
    }
    if (v.is_boolean())         return v.get<bool>() ? 1 : 0;
    if (v.is_string())          return parse_full_int(v.get<std::string>());
    return std::nullopt; // object / array / null
}

// IDs never come from a bool: true/false would invent an id of 1/0.
std::optional<std::int64_t> coerce_id(const nlohmann::json& v) {
    if (v.is_boolean()) return std::nullopt;
    return coerce_int(v);
}

std::optional<int> fit_int(std::optional<std::int64_t> n) {
    if (!n || *n < std::numeric_limits<int>::min() || *n > std::numeric_limits<int>::max()) {
        return std::nullopt;
    }
    return static_cast<int>(*n);
}

std::optional<double> coerce_double(const nlohmann::json& v) {
    if (v.is_number())  return v.get<double>();
    if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
    if (v.is_string())  return parse_full_double(v.get<std::string>());
    return std::nullopt; // object / array / null
}

std::optional<bool> coerce_bool(const nlohmann::json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number())  return v.get<double>() != 0.0;
    if (v.is_string()) {
        std::string s = trim_ascii(v.get<std::string>());
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (s.empty() || s == "false" || s == "0" || s == "no" || s == "off")
            return false;
        if (s == "true" || s == "1" || s == "yes" || s == "on")
            return true;
        return std::nullopt; // unrecognized -> not convertible
    }
    return std::nullopt; // object / array / null
}

namespace {

// find_value returns a pointer to the non-null value at `key`, or nullptr on a
// non-object, a missing key, or an explicit JSON null.
const nlohmann::json* find_value(const nlohmann::json& j, const std::string& key) {
    if (!j.is_object()) return nullptr;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return nullptr;
    return &*it;
}

// j_str pulls a string field, coercing convertible scalars, returning "" on
// missing / null / not-convertible.
std::string j_str(const nlohmann::json& j, const std::string& key) {
    const nlohmann::json* v = find_value(j, key);
    if (!v) return "";
    if (auto s = coerce_string(*v)) return *s;
    return "";
}

int j_int(const nlohmann::json& j, const std::string& key) {
    const nlohmann::json* v = find_value(j, key);
    if (!v) return 0;
    return fit_int(coerce_int(*v)).value_or(0);
}

bool j_bool(const nlohmann::json& j, const std::string& key) {
    const nlohmann::json* v = find_value(j, key);
    if (!v) return false;
    if (auto b = coerce_bool(*v)) return *b;
    return false;
}

// j_audio_id returns the ID of a song from a custom catalog, nullopt if
// there's none.
std::optional<std::int64_t> j_audio_id(const nlohmann::json& j) {
    const nlohmann::json* v = find_value(j, "audio_id");
    return v ? coerce_id(*v) : std::nullopt;
}

std::int64_t j_int64(const nlohmann::json& j, const std::string& key) {
    const nlohmann::json* v = find_value(j, key);
    if (!v) return 0;
    if (auto n = coerce_int(*v)) return *n;
    return 0;
}

} // anonymous

std::optional<double> offset_to_seconds(const std::string& offset) {
    if (offset.empty()) return std::nullopt;

    // Split on ':' into up to three colon-separated components.
    std::vector<std::string> parts;
    std::string cur;
    for (char ch : offset) {
        if (ch == ':') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    parts.push_back(cur);

    if (parts.empty() || parts.size() > 3) return std::nullopt;

    auto parse_component = [](const std::string& s) -> std::optional<double> {
        if (s.empty()) return std::nullopt;
        try {
            std::size_t consumed = 0;
            double v = std::stod(s, &consumed);
            if (consumed != s.size()) return std::nullopt; // trailing junk
            return v;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    };

    double total = 0.0;
    for (const auto& p : parts) {
        auto v = parse_component(p);
        if (!v) return std::nullopt;
        total = total * 60.0 + *v;
    }
    return total;
}

std::map<std::string, nlohmann::json> extract_extras(
    const nlohmann::json& obj,
    const std::vector<std::string>& known) {
    std::map<std::string, nlohmann::json> out;
    if (!obj.is_object()) return out;
    std::set<std::string> known_set(known.begin(), known.end());
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (known_set.count(it.key()) == 0) {
            out.emplace(it.key(), it.value());
        }
    }
    return out;
}

AppleMusicMetadata parse_apple_music(const nlohmann::json& j) {
    AppleMusicMetadata m;
    m.artist_name        = j_str(j, "artistName");
    m.url                = j_str(j, "url");
    m.duration_in_millis = j_int(j, "durationInMillis");
    m.name               = j_str(j, "name");
    m.isrc               = j_str(j, "isrc");
    m.album_name         = j_str(j, "albumName");
    m.track_number       = j_int(j, "trackNumber");
    m.composer_name      = j_str(j, "composerName");
    m.disc_number        = j_int(j, "discNumber");
    m.release_date       = j_str(j, "releaseDate");
    m.extras = extract_extras(j, {
        "artistName", "url", "durationInMillis", "name", "isrc",
        "albumName", "trackNumber", "composerName", "discNumber", "releaseDate",
    });
    m.raw_response = j.dump();
    return m;
}

SpotifyMetadata parse_spotify(const nlohmann::json& j) {
    SpotifyMetadata m;
    m.id           = j_str(j, "id");
    m.name         = j_str(j, "name");
    m.duration_ms  = j_int(j, "duration_ms");
    m.explicit_    = j_bool(j, "explicit");
    m.popularity   = j_int(j, "popularity");
    m.track_number = j_int(j, "track_number");
    m.type         = j_str(j, "type");
    m.uri          = j_str(j, "uri");
    m.extras = extract_extras(j, {
        "id", "name", "duration_ms", "explicit", "popularity",
        "track_number", "type", "uri",
    });
    m.raw_response = j.dump();
    return m;
}

DeezerMetadata parse_deezer(const nlohmann::json& j) {
    DeezerMetadata m;
    m.id       = j_int(j, "id");
    m.title    = j_str(j, "title");
    m.duration = j_int(j, "duration");
    m.link     = j_str(j, "link");
    m.extras = extract_extras(j, {"id", "title", "duration", "link"});
    m.raw_response = j.dump();
    return m;
}

NapsterMetadata parse_napster(const nlohmann::json& j) {
    NapsterMetadata m;
    m.id          = j_str(j, "id");
    m.name        = j_str(j, "name");
    m.isrc        = j_str(j, "isrc");
    m.artist_name = j_str(j, "artistName");
    m.album_name  = j_str(j, "albumName");
    m.extras = extract_extras(j, {"id", "name", "isrc", "artistName", "albumName"});
    m.raw_response = j.dump();
    return m;
}

MusicBrainzEntry parse_musicbrainz(const nlohmann::json& j) {
    MusicBrainzEntry m;
    m.id     = j_str(j, "id");
    if (j.is_object()) {
        auto it = j.find("score");
        if (it != j.end()) m.score = *it;
    }
    m.title  = j_str(j, "title");
    m.length = j_int(j, "length");
    m.extras = extract_extras(j, {"id", "score", "title", "length"});
    m.raw_response = j.dump();
    return m;
}

RecognitionResult parse_recognition(const nlohmann::json& j) {
    RecognitionResult r;
    r.timecode     = j_str(j, "timecode");
    r.audio_id     = j_audio_id(j);
    r.artist       = j_str(j, "artist");
    r.title        = j_str(j, "title");
    r.album        = j_str(j, "album");
    r.release_date = j_str(j, "release_date");
    r.label        = j_str(j, "label");
    r.song_link    = j_str(j, "song_link");
    r.isrc         = j_str(j, "isrc");
    r.upc          = j_str(j, "upc");

    if (j.is_object()) {
        auto it = j.find("apple_music");
        if (it != j.end() && it->is_object()) r.apple_music = parse_apple_music(*it);
        it = j.find("spotify");
        if (it != j.end() && it->is_object()) r.spotify = parse_spotify(*it);
        it = j.find("deezer");
        if (it != j.end() && it->is_object()) r.deezer = parse_deezer(*it);
        it = j.find("napster");
        if (it != j.end() && it->is_object()) r.napster = parse_napster(*it);
        it = j.find("musicbrainz");
        if (it != j.end() && it->is_array()) {
            for (const auto& e : *it) r.musicbrainz.push_back(parse_musicbrainz(e));
        }
    }

    r.extras = extract_extras(j, {
        "timecode", "audio_id", "artist", "title", "album", "release_date",
        "label", "song_link", "isrc", "upc",
        "apple_music", "spotify", "deezer", "napster", "musicbrainz",
    });
    r.raw_response = j.dump();
    return r;
}

EnterpriseChunkResult parse_enterprise_chunk(const nlohmann::json& j) {
    EnterpriseChunkResult c;
    c.offset = j_str(j, "offset");
    if (j.is_object()) {
        auto it = j.find("songs");
        if (it != j.end() && it->is_array()) {
            for (const auto& song : *it) {
                if (!song.is_object()) continue;
                EnterpriseMatch m;
                m.score        = j_int(song, "score");
                m.timecode     = j_str(song, "timecode");
                m.audio_id     = j_audio_id(song);
                m.artist       = j_str(song, "artist");
                m.title        = j_str(song, "title");
                m.album        = j_str(song, "album");
                m.release_date = j_str(song, "release_date");
                m.label        = j_str(song, "label");
                m.isrc         = j_str(song, "isrc");
                m.upc          = j_str(song, "upc");
                m.song_link    = j_str(song, "song_link");
                m.start_offset = j_int(song, "start_offset");
                m.end_offset   = j_int(song, "end_offset");
                m.extras = extract_extras(song, {
                    "score", "timecode", "audio_id", "artist", "title", "album",
                    "release_date", "label", "isrc", "upc", "song_link",
                    "start_offset", "end_offset",
                });
                m.raw_response = song.dump();
                c.songs.push_back(std::move(m));
            }
        }
    }
    c.extras = extract_extras(j, {"songs", "offset"});
    c.raw_response = j.dump();
    return c;
}

std::optional<RecognitionResult> parse_recognition_body(const nlohmann::json& body) {
    const nlohmann::json* result = find_value(body, "result");
    // A list has all the matches in a custom catalog (all=true): the first one counts.
    if (result && result->is_array()) result = result->empty() ? nullptr : &result->front();
    if (!result || !result->is_object()) return std::nullopt;
    return parse_recognition(*result);
}

std::vector<EnterpriseMatch> parse_enterprise_body(const nlohmann::json& body) {
    std::vector<EnterpriseMatch> out;
    const auto* chunks = result_array_or_null(body);
    if (!chunks) return out;
    for (const auto& j : *chunks) {
        auto chunk = parse_enterprise_chunk(j);
        // The chunk offset anchors the fragment within the user's file. Each
        // match's start_offset / end_offset are milliseconds within the
        // fragment; add the file anchor to get absolute file seconds. In whole
        // milliseconds, divided once: 24 + 9.02 is 33.019999999999996, while
        // 33020 / 1000 is 33.02.
        auto base = offset_to_seconds(chunk.offset);
        for (auto& song : chunk.songs) {
            if (base) {
                const double base_ms = std::round(*base * 1000.0);
                song.start_seconds = (base_ms + song.start_offset) / 1000.0;
                // Without an end_offset, the end is unknown.
                if (song.end_offset != 0) song.end_seconds = (base_ms + song.end_offset) / 1000.0;
            }
            out.push_back(std::move(song));
        }
    }
    return out;
}

LyricsResult parse_lyrics(const nlohmann::json& j) {
    LyricsResult r;
    r.artist     = j_str(j, "artist");
    r.title      = j_str(j, "title");
    r.lyrics     = j_str(j, "lyrics");
    r.song_id    = j_int(j, "song_id");
    r.media      = j_str(j, "media");
    r.full_title = j_str(j, "full_title");
    r.artist_id  = j_int(j, "artist_id");
    r.song_link  = j_str(j, "song_link");
    r.extras = extract_extras(j, {
        "artist", "title", "lyrics", "song_id", "media",
        "full_title", "artist_id", "song_link",
    });
    r.raw_response = j.dump();
    return r;
}

Stream parse_stream(const nlohmann::json& j) {
    Stream s;
    s.radio_id          = j_int(j, "radio_id");
    s.url               = j_str(j, "url");
    s.stream_running    = j_bool(j, "stream_running");
    s.longpoll_category = j_str(j, "longpoll_category");
    s.extras = extract_extras(j, {"radio_id", "url", "stream_running", "longpoll_category"});
    s.raw_response = j.dump();
    return s;
}

StreamCallbackSong parse_stream_callback_song(const nlohmann::json& j) {
    StreamCallbackSong s;
    s.score        = j_int(j, "score");
    s.artist       = j_str(j, "artist");
    s.title        = j_str(j, "title");
    s.album        = j_str(j, "album");
    s.release_date = j_str(j, "release_date");
    s.label        = j_str(j, "label");
    s.song_link    = j_str(j, "song_link");
    s.isrc         = j_str(j, "isrc");
    s.upc          = j_str(j, "upc");
    s.audio_id     = j_audio_id(j);

    if (j.is_object()) {
        auto it = j.find("apple_music");
        if (it != j.end() && it->is_object()) s.apple_music = parse_apple_music(*it);
        it = j.find("spotify");
        if (it != j.end() && it->is_object()) s.spotify = parse_spotify(*it);
        it = j.find("deezer");
        if (it != j.end() && it->is_object()) s.deezer = parse_deezer(*it);
        it = j.find("napster");
        if (it != j.end() && it->is_object()) s.napster = parse_napster(*it);
        it = j.find("musicbrainz");
        if (it != j.end() && it->is_array()) {
            for (const auto& e : *it) s.musicbrainz.push_back(parse_musicbrainz(e));
        }
    }

    s.extras = extract_extras(j, {
        "score", "artist", "title", "album", "release_date", "label",
        "song_link", "isrc", "upc", "audio_id",
        "apple_music", "spotify", "deezer", "napster", "musicbrainz",
    });
    return s;
}

namespace {

// objects_in returns the objects of the array at `key`, without the entries
// that aren't objects.
std::vector<const nlohmann::json*> objects_in(const nlohmann::json& j, const std::string& key) {
    std::vector<const nlohmann::json*> out;
    const nlohmann::json* v = find_value(j, key);
    if (!v || !v->is_array()) return out;
    for (const auto& entry : *v) {
        if (entry.is_object()) out.push_back(&entry);
    }
    return out;
}

// read_match reads what a callback's `result` and a stored play have in common.
// Returns false if there's no song in it.
bool read_match(const nlohmann::json& j, StreamCallbackMatch& m) {
    m.radio_id    = j_int64(j, "radio_id");
    m.timestamp   = j_str(j, "timestamp");
    m.play_length = j_int(j, "play_length");
    const auto songs = objects_in(j, "results");
    if (songs.empty()) return false;
    m.song = parse_stream_callback_song(*songs.front());
    for (std::size_t i = 1; i < songs.size(); ++i) {
        m.alternatives.push_back(parse_stream_callback_song(*songs[i]));
    }
    return true;
}

} // anonymous

StreamCallbackMatch parse_stream_callback_match(const nlohmann::json& result_obj,
                                                const std::string& full_body) {
    StreamCallbackMatch m;
    if (!read_match(result_obj, m)) {
        throw AudDSerializationError("callback result.results is empty", full_body);
    }
    m.extras = extract_extras(result_obj, {
        "radio_id", "timestamp", "play_length", "results",
    });
    m.raw_response = full_body;
    return m;
}

StreamCallbackNotification parse_stream_callback_notification(
    const nlohmann::json& notification_obj,
    int outer_time,
    const std::string& full_body) {
    StreamCallbackNotification n;
    n.radio_id             = j_int64(notification_obj, "radio_id");
    if (const nlohmann::json* v = find_value(notification_obj, "stream_running")) {
        if (auto b = coerce_bool(*v)) n.stream_running = *b;
    }
    n.notification_code    = j_int(notification_obj, "notification_code");
    n.notification_message = j_str(notification_obj, "notification_message");
    n.time = outer_time;
    n.extras = extract_extras(notification_obj, {
        "radio_id", "stream_running", "notification_code", "notification_message",
    });
    n.raw_response = full_body;
    return n;
}

StreamPlaysPage parse_stream_plays_body(const nlohmann::json& body) {
    StreamPlaysPage page;
    const nlohmann::json* result = find_value(body, "result");
    if (!result) return page;
    for (const auto* j : objects_in(*result, "plays")) {
        StreamPlay p;
        read_match(*j, p); // a play without a song is a play, too
        p.play_id    = j_str(*j, "play_id");
        p.start_time = j_int64(*j, "start_time");
        p.extras = extract_extras(*j, {
            "play_id", "start_time", "radio_id", "timestamp", "play_length", "results",
        });
        p.raw_response = j->dump();
        page.plays.push_back(std::move(p));
    }
    page.next_cursor = j_str(*result, "next_cursor");
    page.extras = extract_extras(*result, {"plays", "next_cursor"});
    page.raw_response = result->dump();
    return page;
}

std::vector<StreamReportRow> parse_stream_report_body(const nlohmann::json& body) {
    std::vector<StreamReportRow> rows;
    const nlohmann::json* result = find_value(body, "result");
    if (!result) return rows;
    for (const auto* j : objects_in(*result, "rows")) {
        StreamReportRow r;
        r.radio_id    = j_int64(*j, "radio_id");
        r.date        = j_str(*j, "date");
        r.artist      = j_str(*j, "artist");
        r.title       = j_str(*j, "title");
        r.album       = j_str(*j, "album");
        r.label       = j_str(*j, "label");
        r.isrc        = j_str(*j, "isrc");
        r.upc         = j_str(*j, "upc");
        r.audio_id    = j_audio_id(*j);
        r.plays       = j_int(*j, "plays");
        r.play_length = j_int64(*j, "play_length");
        r.extras = extract_extras(*j, {
            "radio_id", "date", "artist", "title", "album", "label", "isrc", "upc",
            "audio_id", "plays", "play_length",
        });
        r.raw_response = j->dump();
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<CatalogSong> parse_catalog_body(const nlohmann::json& body) {
    std::vector<CatalogSong> songs;
    for (const auto* j : objects_in(body, "result")) {
        CatalogSong s;
        s.audio_id    = j_audio_id(*j).value_or(0);
        s.duration_ms = j_int64(*j, "duration_ms");
        s.extras = extract_extras(*j, {"audio_id", "duration_ms"});
        s.raw_response = j->dump();
        songs.push_back(std::move(s));
    }
    return songs;
}

std::string branded_message(const nlohmann::json& result) {
    if (!result.is_object()) return "";
    std::string artist = j_str(result, "artist");
    std::string title  = j_str(result, "title");
    if (artist.empty() && title.empty()) return "";
    if (!artist.empty() && !title.empty()) return artist + " — " + title;
    if (!artist.empty()) return artist;
    return title;
}

[[noreturn]] void raise_from_error_response(const nlohmann::json& body,
                                            int http_status,
                                            const std::string& request_id,
                                            bool custom_catalog_context) {
    int code = 0;
    std::string msg;
    std::string request_method;
    std::string branded;
    std::map<std::string, std::string> requested_params;
    std::string raw = body.is_null() ? "" : body.dump();

    if (body.is_object()) {
        auto err_it = body.find("error");
        if (err_it != body.end() && err_it->is_object()) {
            code = j_int(*err_it, "error_code");
            msg  = j_str(*err_it, "error_message");
        }
        auto params_it = body.find("request_params");
        if (params_it == body.end()) params_it = body.find("requested_params");
        if (params_it != body.end() && params_it->is_object()) {
            for (auto it = params_it->begin(); it != params_it->end(); ++it) {
                if (it->is_string()) requested_params[it.key()] = it->get<std::string>();
                else                  requested_params[it.key()] = it->dump();
            }
        }
        request_method = j_str(body, "request_api_method");
        auto result_it = body.find("result");
        if (result_it != body.end()) branded = branded_message(*result_it);
    }

    if (custom_catalog_context && (code == 904 || code == 905)) {
        AudDCustomCatalogAccessError e(code, msg, http_status, request_id);
        e.message          = msg;
        e.requested_params = std::move(requested_params);
        e.request_method   = std::move(request_method);
        e.branded_message  = std::move(branded);
        e.raw_response     = std::move(raw);
        throw e;
    }
    AudDApiError e(code, msg, http_status, request_id);
    e.requested_params = std::move(requested_params);
    e.request_method   = std::move(request_method);
    e.branded_message  = std::move(branded);
    e.raw_response     = std::move(raw);
    throw e;
}

const nlohmann::json* result_array_or_null(const nlohmann::json& body) {
    auto it = body.find("result");
    if (it == body.end() || it->is_null() || !it->is_array()) return nullptr;
    return &*it;
}

bool url_query_has_key(const std::string& url, const std::string& key) {
    auto q = url.find('?');
    if (q == std::string::npos) return false;
    const std::string query = url.substr(q + 1);
    std::size_t pos = 0;
    while (pos <= query.size()) {
        std::size_t amp = query.find('&', pos);
        std::string pair = query.substr(
            pos, amp == std::string::npos ? std::string::npos : amp - pos);
        std::size_t eq = pair.find('=');
        std::string k = (eq == std::string::npos) ? pair : pair.substr(0, eq);
        if (k == key) return true;
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return false;
}

} // namespace audd::internal
