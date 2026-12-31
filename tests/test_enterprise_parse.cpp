// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <doctest.h>

#include <nlohmann/json.hpp>

#include <audd/recognition.hpp>
#include "internal/json_parse.hpp"

using audd::internal::parse_enterprise_body;
using audd::internal::parse_enterprise_chunk;
using audd::internal::offset_to_seconds;

namespace {
// flatten returns the matches of an answer with this `result`.
std::vector<audd::EnterpriseMatch> flatten(const nlohmann::json& result) {
    return parse_enterprise_body({{"status", "success"}, {"result", result}});
}
} // namespace

TEST_CASE("offset_to_seconds parses the documented offset shapes") {
    using doctest::Approx;
    CHECK_FALSE(offset_to_seconds("").has_value());
    CHECK(offset_to_seconds("30").value() == Approx(30.0));
    CHECK(offset_to_seconds("00:30").value() == Approx(30.0));
    CHECK(offset_to_seconds("00:01:00").value() == Approx(60.0));
    CHECK(offset_to_seconds("01:02:03").value() == Approx(3723.0));
    CHECK(offset_to_seconds("12.5").value() == Approx(12.5));
    // Unparseable -> nullopt, never throws.
    CHECK_FALSE(offset_to_seconds("not-a-time").has_value());
    CHECK_FALSE(offset_to_seconds("1:2:3:4").has_value());
    CHECK_FALSE(offset_to_seconds("00::30").has_value());
}

TEST_CASE("enterprise flatten anchors start_seconds/end_seconds to the file") {
    using doctest::Approx;
    auto j = nlohmann::json::parse(R"([
        {
            "offset": "00:01:00",
            "songs": [{
                "artist": "Daft Punk",
                "title": "Get Lucky",
                "start_offset": 4200,
                "end_offset": 11800
            }]
        },
        {
            "songs": [{
                "artist": "No Offset",
                "title": "Untitled",
                "start_offset": 500,
                "end_offset": 9000
            }]
        }
    ])");
    auto matches = flatten(j);
    REQUIRE(matches.size() == 2);

    // Chunk offset 60s + 4200ms / 11800ms fragment-relative.
    REQUIRE(matches[0].start_seconds.has_value());
    REQUIRE(matches[0].end_seconds.has_value());
    CHECK(matches[0].start_seconds.value() == Approx(64.2));
    CHECK(matches[0].end_seconds.value() == Approx(71.8));

    // Chunk with no offset -> seconds stay absent; raw offsets still present.
    CHECK_FALSE(matches[1].start_seconds.has_value());
    CHECK_FALSE(matches[1].end_seconds.has_value());
    CHECK(matches[1].start_offset == 500);
    CHECK(matches[1].end_offset == 9000);
}

TEST_CASE("start_seconds and end_seconds are exact to the millisecond") {
    auto matches = flatten(nlohmann::json::parse(
        R"([{"offset": "00:24", "songs": [{"start_offset": 9020, "end_offset": 9980}]}])"));
    REQUIRE(matches.size() == 1);
    CHECK(matches[0].start_seconds.value() == 33.02);
    CHECK(matches[0].end_seconds.value() == 33.98);
}

// A match from a custom catalog can come without one. An end of 0 would be
// before the start.
TEST_CASE("without an end_offset, the end is unknown") {
    auto matches = flatten(nlohmann::json::parse(
        R"([{"offset": "00:24", "songs": [{"audio_id": 7, "start_offset": 1}, {"audio_id": 8, "start_offset": 1, "end_offset": 0}]}])"));
    REQUIRE(matches.size() == 2);
    for (const auto& m : matches) {
        CHECK(m.start_seconds.value() == 24.001);
        CHECK_FALSE(m.end_seconds.has_value());
    }
}

TEST_CASE("enterprise list entries that are no objects are skipped") {
    auto matches = flatten(nlohmann::json::parse(
        R"([1, null, "x", [], {"offset": "00:12", "songs": [1, null, "x", {"title": "T"}]}, {"songs": "x"}])"));
    REQUIRE(matches.size() == 1);
    CHECK(matches[0].title == "T");
}

TEST_CASE("enterprise chunk parses songs array") {
    auto j = nlohmann::json::parse(R"({
        "offset": "00:00:30",
        "songs": [
            {
                "score": 95,
                "timecode": "00:00:30",
                "artist": "Daft Punk",
                "title": "Get Lucky",
                "album": "RAM",
                "isrc": "USQX91300100",
                "upc": "888837168021",
                "song_link": "https://lis.tn/abcd",
                "start_offset": 0,
                "end_offset": 30
            }
        ]
    })");
    auto c = parse_enterprise_chunk(j);
    CHECK(c.offset == "00:00:30");
    REQUIRE(c.songs.size() == 1);
    CHECK(c.songs[0].artist == "Daft Punk");
    CHECK(c.songs[0].score == 95);
    CHECK(c.songs[0].isrc == "USQX91300100");
    CHECK(c.songs[0].start_offset == 0);
    CHECK(c.songs[0].end_offset == 30);
}

TEST_CASE("enterprise chunk extras capture unknown song-level keys") {
    auto j = nlohmann::json::parse(R"({
        "offset": "00:00:30",
        "songs": [{
            "artist": "x",
            "title": "y",
            "future_field": "future_value"
        }]
    })");
    auto c = parse_enterprise_chunk(j);
    REQUIRE(c.songs.size() == 1);
    REQUIRE(c.songs[0].extras.count("future_field"));
    CHECK(c.songs[0].extras.at("future_field").get<std::string>() == "future_value");
}

TEST_CASE("enterprise song omitting score/isrc/upc/label parses without throwing") {
    // The enterprise endpoint legitimately returns songs with no score and no
    // isrc/upc/label. Parsing must never throw on these absent fields; the
    // corresponding members default (score 0, strings empty).
    auto j = nlohmann::json::parse(R"({
        "offset": "00:01:00",
        "songs": [{
            "timecode": "00:01:00",
            "artist": "Unknown Artist",
            "title": "Untitled",
            "start_offset": 60,
            "end_offset": 90
        }]
    })");
    audd::EnterpriseChunkResult c;
    CHECK_NOTHROW(c = parse_enterprise_chunk(j));
    REQUIRE(c.songs.size() == 1);
    CHECK(c.songs[0].artist == "Unknown Artist");
    CHECK(c.songs[0].title == "Untitled");
    CHECK(c.songs[0].score == 0);       // absent -> default
    CHECK(c.songs[0].isrc.empty());     // absent -> default
    CHECK(c.songs[0].upc.empty());      // absent -> default
    CHECK(c.songs[0].label.empty());    // absent -> default
    CHECK(c.songs[0].start_offset == 60);
    CHECK(c.songs[0].end_offset == 90);
}

TEST_CASE("enterprise song with wrong-typed score does not throw") {
    // Defensive: even if score arrives as an unexpected JSON type, parsing
    // must not throw; the field simply defaults.
    auto j = nlohmann::json::parse(R"({
        "songs": [{
            "score": {"unexpected": "object"},
            "artist": "a",
            "title": "b"
        }]
    })");
    audd::EnterpriseChunkResult c;
    CHECK_NOTHROW(c = parse_enterprise_chunk(j));
    REQUIRE(c.songs.size() == 1);
    CHECK(c.songs[0].score == 0);
    CHECK(c.songs[0].artist == "a");
}

TEST_CASE("enterprise match thumbnail_url") {
    audd::EnterpriseMatch m;
    m.song_link = "https://lis.tn/abcd";
    CHECK(m.thumbnail_url() == "https://lis.tn/abcd?thumb");
    m.song_link = "";
    CHECK(m.thumbnail_url() == "");
}

TEST_CASE("enterprise match streaming_urls returns every provider lis.tn redirects") {
    audd::EnterpriseMatch m;
    m.song_link = "https://lis.tn/abcd";
    auto urls = m.streaming_urls();
    CHECK(urls.size() == 4); // spotify, apple_music, deezer, youtube
    CHECK(urls[audd::StreamingProvider::Spotify] == "https://lis.tn/abcd?spotify");
    CHECK(urls[audd::StreamingProvider::AppleMusic] == "https://lis.tn/abcd?apple");
    CHECK(urls[audd::StreamingProvider::Deezer] == "https://lis.tn/abcd?deezer");
    CHECK(urls[audd::StreamingProvider::YouTube] == "https://lis.tn/abcd?youtube");
    CHECK(urls.count(audd::StreamingProvider::Napster) == 0);
    CHECK(m.streaming_url(audd::StreamingProvider::Napster) == "");
}

TEST_CASE("enterprise custom-catalog match carries audio_id") {
    // Fixture: enterprise_custom_match.json
    auto body = nlohmann::json::parse(R"({
        "status": "success",
        "result": [
            {
                "songs": [
                    {
                        "score": 100,
                        "timecode": "01:45",
                        "audio_id": 146,
                        "start_offset": 0,
                        "end_offset": 11960
                    }
                ],
                "offset": "00:24"
            }
        ],
        "execution_time": "143.512004ms"
    })");
    auto matches = flatten(body["result"]);
    REQUIRE(matches.size() == 1);
    const auto& m = matches[0];
    REQUIRE(m.audio_id.has_value());
    CHECK(*m.audio_id == 146);
    CHECK(m.is_custom_match());
    CHECK_FALSE(m.is_public_match());
    CHECK(m.timecode == "01:45");
    CHECK(m.artist.empty());
    // audio_id is typed, so it is not duplicated into extras.
    CHECK(m.extras.find("audio_id") == m.extras.end());
}

TEST_CASE("enterprise public match has no audio_id") {
    auto j = nlohmann::json::parse(R"({
        "offset": "00:00",
        "songs": [{"score": 100, "artist": "A", "title": "T", "isrc": "US001", "upc": "000"}]
    })");
    auto c = parse_enterprise_chunk(j);
    REQUIRE(c.songs.size() == 1);
    CHECK_FALSE(c.songs[0].audio_id.has_value());
    CHECK_FALSE(c.songs[0].is_custom_match());
    CHECK(c.songs[0].is_public_match());
}
