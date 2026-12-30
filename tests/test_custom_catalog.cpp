// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// The songs of a custom catalog: adding, listing and deleting them on a local
// server, and an audio_id of any size.

#include <doctest.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <limits>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <audd/audd.hpp>
#include "internal/client_internal.hpp"
#include "internal/json_parse.hpp"
#include "test_api.hpp"

using audd::ErrorCategory;
using audd_test::Answer;
using audd_test::Api;
using audd_test::api_error;
using audd_test::broken;
using audd_test::success;
using audd_test::thrown_by;
using nlohmann::json;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;

namespace {

constexpr std::int64_t kBig = 5000000000;
const std::string      kUrl = "https://example.com/song.mp3";

struct Call {
    std::string                                     name;
    std::function<void(audd::CustomCatalogClient&)> run;
    std::string                                     asked;
    std::string                                     sent; // if the connection breaks
};
const std::vector<Call> kCalls = {
    {"add", [](audd::CustomCatalogClient& c) { c.add(7, kUrl); }, "upload audio_id=7 url=" + kUrl + "\n",
     "upload audio_id=7 url=" + kUrl + "\n"},
    {"list", [](audd::CustomCatalogClient& c) { c.list(); }, "list\n", "list\nlist\nlist\n"},
    {"del", [](audd::CustomCatalogClient& c) { c.del(7); }, "delete audio_id=7\n", "delete audio_id=7\n"},
};

Answer html(int status) {
    Answer a;
    a.body         = "<html>an error</html>";
    a.content_type = "text/html";
    a.status       = status;
    return a;
}

} // namespace

// ---------- list and del ----------

TEST_CASE("list returns the songs of the custom catalog") {
    Api api({success(R"([{"audio_id":7,"duration_ms":238034,"added":"2026-12-30"},)"
                     R"({"audio_id":5000000000,"duration_ms":215102}])")});
    const std::vector<audd::CatalogSong> songs = api.client.custom_catalog().list();
    CHECK(api.asked() == "list\n");
    REQUIRE(songs.size() == 2);
    CHECK(songs[0].audio_id == 7);
    CHECK(songs[0].duration_ms == 238034);
    CHECK(json(songs[0].extras).dump() == R"({"added":"2026-12-30"})");
    CHECK(json::parse(songs[0].raw_response)["duration_ms"] == 238034);
    CHECK(songs[1].audio_id == kBig);
    CHECK(songs[1].duration_ms == 215102);
    CHECK(songs[1].extras.empty());
}

TEST_CASE("without a list, the custom catalog has no songs") {
    std::vector<Answer> answers = {{R"({"status":"success"})"}};
    for (const std::string result : {"[]", "null", "\"nothing\"", "7", "{}", R"({"a":{"audio_id":7}})"}) {
        answers.push_back(success(result));
    }
    for (const auto& answer : answers) {
        CAPTURE(answer.body);
        Api api({answer});
        CHECK(api.client.custom_catalog().list().empty());
    }
}

TEST_CASE("an odd entry in the custom catalog's list is no error") {
    Api api({success(R"([{"audio_id":"7","duration_ms":"238034"},"?",null,[],{"audio_id":8,"duration_ms":{}},{}])")});
    const auto songs = api.client.custom_catalog().list();
    REQUIRE(songs.size() == 3);
    CHECK(songs[0].audio_id == 7);
    CHECK(songs[0].duration_ms == 238034);
    CHECK(songs[1].audio_id == 8);
    CHECK(songs[1].duration_ms == 0);
    CHECK(songs[2].audio_id == 0);
}

// ---------- what the three methods have in common ----------

TEST_CASE("each method of the custom catalog sends one request with the token") {
    std::string           warning;
    audd::ClientConfig    config;
    config.on_deprecation = [&](const std::string& message) { warning = message; };
    CHECK(audd::AudD("t").internal()->api_base == "https://api.audd.io");
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        Answer answer = success("null");
        answer.body.insert(1, R"("warning":{"error_code":51,"error_message":"old"},)");
        warning.clear();
        Api api({answer}, config);
        call.run(api.client.custom_catalog());
        CHECK(api.asked() == call.asked);
        CHECK(api.tokens() == "t ");
        CHECK(warning == "old");
    }
}

// A list is sent again like every read, a deletion only if nothing was sent,
// and an upload never.
TEST_CASE("what the custom catalog sends again") {
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        Api api({broken()});
        CHECK_THROWS_AS(call.run(api.client.custom_catalog()), audd::AudDConnectionError);
        CHECK(api.asked() == call.sent);
    }

    // Without a connection, only the pauses between the attempts take time.
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        const bool         upload = call.name == "add";
        audd::ClientConfig config;
        config.backoff_factor = upload ? seconds(20) : milliseconds(100);
        audd::AudD client("t", config);
        client.internal()->api_base = "http://127.0.0.1:9";
        const auto start = steady_clock::now();
        CHECK_THROWS_AS(call.run(client.custom_catalog()), audd::AudDConnectionError);
        if (upload) CHECK(steady_clock::now() - start < seconds(20));
        else        CHECK(steady_clock::now() - start >= milliseconds(300));
    }
}

TEST_CASE("each method says that the account has no access to a custom catalog") {
    for (const auto& call : kCalls) {
        for (const int code : {904, 905}) {
            CAPTURE(call.name);
            CAPTURE(code);
            Api api({api_error(code, "a reason")});
            const auto e = thrown_by([&] { call.run(api.client.custom_catalog()); });
            CHECK(e.error_code == code);
            CHECK(e.message == "a reason");
            CHECK(std::string(e.what()).find("Using a custom catalog requires") != std::string::npos);
            CHECK(std::string(e.what()).find("api@audd.io") != std::string::npos);
            CHECK_THROWS_AS(call.run(api.client.custom_catalog()), audd::AudDCustomCatalogAccessError);
        }
    }
}

TEST_CASE("an upload explains that the file is too large") {
    Api api({html(413)});
    const auto upload = [&] { api.client.custom_catalog().add(7, audd::Source{audd::SourceBytes{{1, 2, 3}}}); };
    CHECK_THROWS_AS(upload(), audd::AudDInvalidAudioError);
    const auto e = thrown_by(upload);
    CHECK(e.error_code == 0);
    CHECK(e.http_status == 413);
    CHECK(e.message == "HTTP 413: the file is too large to upload. Pass its URL instead, and our server downloads it");
    CHECK(e.raw_response == "<html>an error</html>");
    CHECK(audd::AudDInvalidAudioError(0, "m", 413, "r").category() == ErrorCategory::InvalidAudio);

    Api other({html(502)});
    CHECK(thrown_by([&] { other.client.custom_catalog().add(7, kUrl); }).message ==
          "HTTP 502 with non-JSON response body");
    Api plays({html(413)}); // only an upload explains it
    CHECK(thrown_by([&] { plays.client.streams().plays_page(); }).message == "HTTP 413 with non-JSON response body");
}

TEST_CASE("too many uploads at the same time are a rate limit") {
    Api api({api_error(614, "Too many uploads at once.")});
    CHECK(thrown_by([&] { api.client.custom_catalog().add(7, kUrl); }).category() == ErrorCategory::RateLimit);
}

// The API can take a minute to answer, and an upload also has to get there.
TEST_CASE("each method of the custom catalog waits longer than the server") {
    CHECK(audd::AudD("t").internal()->catalog_timeout == seconds(90));
    CHECK(audd::AudD("t").internal()->upload_timeout == seconds(300));
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        audd::ClientConfig config;
        config.standard_timeout = milliseconds(1);
        config.max_attempts     = 1;
        Api api({success("null")}, config);
        api.delay_ms = 300;
        auto* internal = api.client.internal();
        const bool upload = call.name == "add";
        internal->upload_timeout  = upload ? seconds(30) : milliseconds(1);
        internal->catalog_timeout = upload ? milliseconds(1) : seconds(30);
        CHECK_NOTHROW(call.run(api.client.custom_catalog()));
        internal->upload_timeout = internal->catalog_timeout = milliseconds(1);
        CHECK_THROWS_AS(call.run(api.client.custom_catalog()), audd::AudDConnectionError);
        internal->config.standard_timeout = seconds(30); // a longer one counts
        CHECK_NOTHROW(call.run(api.client.custom_catalog()));
    }
}

TEST_CASE("the async twins of the custom catalog's methods") {
    Api api({success("null"), success(R"([{"audio_id":7,"duration_ms":1}])"), success("null")});
    auto& catalog = api.client.custom_catalog();
    auto added = catalog.add_async(kBig, kUrl);
    CHECK(added.wait_for(seconds(30)) == std::future_status::ready); // it runs by itself
    added.get();
    auto songs = catalog.list_async();
    CHECK(songs.wait_for(seconds(30)) == std::future_status::ready);
    CHECK(songs.get().size() == 1);
    auto deleted = catalog.del_async(kBig);
    CHECK(deleted.wait_for(seconds(30)) == std::future_status::ready);
    deleted.get();
    CHECK(api.asked() == "upload audio_id=5000000000 url=" + kUrl + "\nlist\ndelete audio_id=5000000000\n");
}

// ---------- an audio_id of any size ----------

TEST_CASE("the custom catalog takes an audio_id of any size") {
    Api api({success("null")});
    auto& catalog = api.client.custom_catalog();
    catalog.add(std::numeric_limits<std::int64_t>::max(), kUrl);
    catalog.del(std::numeric_limits<std::int64_t>::max());
    CHECK(api.asked() == "upload audio_id=9223372036854775807 url=" + kUrl + "\ndelete audio_id=9223372036854775807\n");
}

TEST_CASE("a match has an audio_id of any size") {
    for (const std::int64_t id : {std::int64_t{1}, std::int64_t{2147483648}, kBig, std::int64_t{9007199254740991}}) {
        CAPTURE(id);
        const json song = {{"title", "T"}, {"audio_id", id}};

        const auto match = audd::internal::parse_recognition(song);
        CHECK(match.audio_id == id);
        CHECK(match.is_custom_match());
        CHECK_FALSE(match.is_public_match());

        const auto chunk = audd::internal::parse_enterprise_chunk({{"offset", "00:00"}, {"songs", json::array({song})}});
        REQUIRE(chunk.songs.size() == 1);
        CHECK(chunk.songs[0].audio_id == id);
        CHECK_FALSE(chunk.songs[0].is_public_match());

        CHECK(audd::internal::parse_stream_callback_song(song).audio_id == id);

        const auto rows = audd::internal::parse_stream_report_body({{"result", {{"rows", json::array({song})}}}});
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].audio_id == id);
    }
}

TEST_CASE("recognize takes the first of several matches in a custom catalog") {
    const auto result = [](const std::string& text) {
        return audd::internal::parse_recognition_body(json::parse(R"({"status":"success","result":)" + text + "}"));
    };
    const auto match = result(R"([{"score":100,"timecode":"01:03","audio_id":51885},{"score":90,"audio_id":7}])");
    REQUIRE(match.has_value());
    CHECK(match->audio_id == 51885);
    CHECK(match->timecode == "01:03");
    for (const std::string none : {"[]", "[\"?\"]", "[null]", "[[]]"}) {
        CAPTURE(none);
        CHECK_FALSE(result(none).has_value());
    }
}
