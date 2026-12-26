// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include <doctest.h>

#include <string>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#endif

#include <audd/callback.hpp>
#include <audd/error.hpp>

namespace {

audd::StreamCallbackMatch match_of(const std::string& body) {
    auto ev = audd::parse_callback(body);
    REQUIRE(audd::is_match(ev));
    return std::get<audd::StreamCallbackMatch>(ev);
}

audd::StreamCallbackNotification notification_of(const std::string& body) {
    auto ev = audd::parse_callback(body);
    REQUIRE(audd::is_notification(ev));
    return std::get<audd::StreamCallbackNotification>(ev);
}

std::string repeat(const std::string& s, int n) {
    std::string out;
    out.reserve(s.size() * static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) out += s;
    return out;
}

} // namespace

TEST_CASE("parse_callback decodes a single-result match") {
    std::string body = R"({
        "result": {
            "radio_id": 7,
            "timestamp": "2026-01-01 00:00:00",
            "play_length": 180,
            "results": [
                {
                    "score": 100,
                    "artist": "Daft Punk",
                    "title": "Get Lucky"
                }
            ]
        }
    })";
    auto ev = audd::parse_callback(body);
    REQUIRE(audd::is_match(ev));
    auto& m = std::get<audd::StreamCallbackMatch>(ev);
    CHECK(m.radio_id == 7);
    CHECK(m.song.artist == "Daft Punk");
    CHECK(m.song.title == "Get Lucky");
    CHECK(m.alternatives.empty());
    CHECK(m.play_length == 180);
}

TEST_CASE("parse_callback splits results into song + alternatives") {
    std::string body = R"({
        "result": {
            "radio_id": 8,
            "results": [
                {"artist": "Variant A", "title": "Original"},
                {"artist": "Variant B", "title": "Cover"}
            ]
        }
    })";
    auto ev = audd::parse_callback(body);
    REQUIRE(audd::is_match(ev));
    auto& m = std::get<audd::StreamCallbackMatch>(ev);
    CHECK(m.song.artist == "Variant A");
    REQUIRE(m.alternatives.size() == 1);
    CHECK(m.alternatives[0].artist == "Variant B");
}

TEST_CASE("parse_callback decodes a notification") {
    std::string body = R"({
        "notification": {
            "radio_id": 7,
            "stream_running": false,
            "notification_code": 100,
            "notification_message": "stream stopped"
        },
        "time": 1700000000
    })";
    auto ev = audd::parse_callback(body);
    REQUIRE(audd::is_notification(ev));
    auto& n = std::get<audd::StreamCallbackNotification>(ev);
    CHECK(n.radio_id == 7);
    CHECK(n.notification_code == 100);
    CHECK(n.notification_message == "stream stopped");
    CHECK(n.time == 1700000000);
    REQUIRE(n.stream_running.has_value());
    CHECK_FALSE(*n.stream_running);
}

TEST_CASE("parse_callback rejects bodies missing both result and notification") {
    std::string body = R"({"foo": "bar"})";
    CHECK_THROWS_AS(audd::parse_callback(body), audd::AudDSerializationError);
}

TEST_CASE("parse_callback rejects empty results array") {
    std::string body = R"({"result": {"radio_id": 1, "results": []}})";
    CHECK_THROWS_AS(audd::parse_callback(body), audd::AudDSerializationError);
}

TEST_CASE("parse_callback rejects invalid json") {
    CHECK_THROWS_AS(audd::parse_callback("{not json"), audd::AudDSerializationError);
}

TEST_CASE("a match keeps its good fields when others have the wrong type") {
    auto m = match_of(R"({"result": {"radio_id": [7], "timestamp": {"a": 1}, "play_length": [1],
                                     "results": [1, null, "x", {"title": 7, "score": "85"}]}})");
    CHECK(m.song.title == "7");
    CHECK(m.song.score == 85);
    CHECK(m.alternatives.empty());
    CHECK(m.radio_id == 0);
    CHECK(m.timestamp.empty());
    CHECK(m.play_length == 0);
}

TEST_CASE("a number that doesn't fit an int leaves only its field empty") {
    for (const std::string number : {"2147483648", "-2147483649", "5000000000", "\"5000000000\"",
                                     "9223372036854775807", "99999999999999999999", "1e19", "-1e19"}) {
        CAPTURE(number);
        auto m = match_of(R"({"result": {"radio_id": 7, "play_length": )" + number +
                          R"(, "results": [{"title": "T", "score": )" + number +
                          R"(, "audio_id": )" + number + "}]}}");
        CHECK(m.radio_id == 7);
        CHECK(m.play_length == 0);
        CHECK(m.song.title == "T");
        CHECK(m.song.score == 0);
        CHECK_FALSE(m.song.audio_id.has_value());

        auto n = notification_of(R"({"notification": {"radio_id": 3, "notification_code": )" + number +
                                 R"(, "notification_message": "can't connect"}, "time": )" + number + "}");
        CHECK(n.radio_id == 3);
        CHECK(n.notification_code == 0);
        CHECK(n.notification_message == "can't connect");
        CHECK(n.time == 0);
    }
}

TEST_CASE("a notification that is no object doesn't hide the recognized song") {
    for (const std::string value : {"null", "\"x\"", "7", "[]", "[1]"}) {
        CAPTURE(value);
        CHECK(match_of(R"({"notification": )" + value +
                       R"(, "result": {"results": [{"title": "T"}]}})").song.title == "T");
    }
}

TEST_CASE("a song from the custom catalog has its audio_id") {
    auto m = match_of(R"({"result": {"results": [{"audio_id": 42, "score": 90}, {"audio_id": "43"}]}})");
    CHECK(m.song.audio_id == 42);
    CHECK(m.song.extras.count("audio_id") == 0);
    REQUIRE(m.alternatives.size() == 1);
    CHECK(m.alternatives[0].audio_id == 43);
    CHECK_FALSE(match_of(R"({"result": {"results": [{"title": "T"}]}})").song.audio_id.has_value());
}

TEST_CASE("the time of a notification is converted, or 0") {
    const std::string rest = R"("notification": {"radio_id": [3], "notification_code": {"a": 1},
                                                 "notification_message": "can't connect"}})";
    CHECK(notification_of(R"({"time": 1766358000, )" + rest).time == 1766358000);
    CHECK(notification_of(R"({"time": "1766358000", )" + rest).time == 1766358000);
    for (const std::string value : {"{\"a\": 1}", "[1]", "null", "\"soon\"", "1e300"}) {
        CAPTURE(value);
        auto n = notification_of(R"({"time": )" + value + ", " + rest);
        CHECK(n.time == 0);
        CHECK(n.radio_id == 0);
        CHECK(n.notification_code == 0);
        CHECK(n.notification_message == "can't connect");
    }
}

TEST_CASE("a body that is no callback throws AudDSerializationError") {
    const std::vector<std::string> bodies = {
        "", "hello", "null", "7", "\"x\"", "[]", "{}",
        R"({"notification": null})", R"({"notification": []})", R"({"notification": "x"})",
        R"({"result": null})", R"({"result": []})", R"({"result": "x"})", R"({"result": {}})",
        R"({"result": {"results": null}})", R"({"result": {"results": "x"}})",
        R"({"result": {"results": [1, null, "x", []]}})",
        repeat("[", 100000), repeat("{\"a\":", 100000),
    };
    for (const auto& body : bodies) {
        CAPTURE(body.substr(0, 60));
        CHECK_THROWS_AS(audd::parse_callback(body), audd::AudDSerializationError);
    }
}

TEST_CASE("a callback body that is nested too deeply throws AudDSerializationError") {
    const int levels = 100000;
    CHECK_THROWS_AS(audd::parse_callback(R"({"result": {"results": [{"title": "T"}], "x": )" +
                                         repeat("[", levels) + repeat("]", levels) + "}}"),
                    audd::AudDSerializationError);
}

#if !defined(_WIN32)
TEST_CASE("a small stack is enough for every callback that is accepted") {
    // Threads have a stack of 512 KB on macOS, and less on some servers.
    const auto nested = [](int levels) {
        return R"({"result": {"results": [{"title": "T"}], "x": )" + repeat("[", levels) +
               repeat("]", levels) + "}}";
    };
    struct Parsed {
        std::string body;
        bool        accepted = false;
    };
    const auto accepted = [&nested](int levels) {
        Parsed parsed{nested(levels)};
        pthread_attr_t attr;
        REQUIRE(pthread_attr_init(&attr) == 0);
        REQUIRE(pthread_attr_setstacksize(&attr, 512 * 1024) == 0);
        pthread_t thread;
        REQUIRE(pthread_create(&thread, &attr, [](void* p) -> void* {
                    auto* one = static_cast<Parsed*>(p);
                    try {
                        audd::parse_callback(one->body);
                        one->accepted = true;
                    } catch (const audd::AudDSerializationError&) {
                    }
                    return nullptr;
                }, &parsed) == 0);
        pthread_join(thread, nullptr);
        pthread_attr_destroy(&attr);
        return parsed.accepted;
    };
    CHECK(accepted(50));
    CHECK_FALSE(accepted(150));
    CHECK_FALSE(accepted(5000));
}
#endif

TEST_CASE("the radio_id of a notification has as many digits as the one of a match") {
    CHECK(match_of(R"({"result": {"radio_id": 5000000000, "results": [{"title": "T"}]}})").radio_id == 5000000000);
    CHECK(notification_of(R"({"notification": {"radio_id": 5000000000, "notification_code": 650}})").radio_id == 5000000000);
    CHECK(notification_of(R"({"notification": {"radio_id": "7", "notification_code": 650}})").radio_id == 7);
    CHECK(notification_of(R"({"notification": {"radio_id": 1e300, "notification_code": 650}})").radio_id == 0);
}

TEST_CASE("handle_callback alias") {
    std::string body = R"({"notification": {"radio_id": 1, "notification_code": 1, "notification_message": "x"}})";
    auto ev = audd::handle_callback(body);
    REQUIRE(audd::is_notification(ev));
}
