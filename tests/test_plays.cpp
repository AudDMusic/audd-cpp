// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Stored plays and airplay reports, asked for from a local server. The
// fixtures are copies of the shared audd-openapi fixtures.

#include <doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#if defined(__cpp_lib_ranges)
#include <ranges>
#endif

#include <nlohmann/json.hpp>

#include <audd/audd.hpp>
#include "internal/client_internal.hpp"
#include "test_support.hpp"

using audd::ErrorCategory;
using audd_test::read_fixture;
using nlohmann::json;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::system_clock;

namespace {

constexpr std::int64_t kDay   = 24 * 60 * 60;
constexpr std::int64_t kStart = 1797724800; // December 20, 2026, 00:00 UTC

system_clock::time_point at(std::int64_t unix_time) {
    return system_clock::time_point(seconds(unix_time));
}

const system_clock::time_point kFrom = at(kStart);
const system_clock::time_point kTo   = at(kStart + kDay);

struct Answer {
    std::string body;
    std::string content_type        = "application/json"; // "" for none
    std::string content_disposition = "";
    int         status              = 200;
    bool        broken              = false; // the connection ends before the body
};

Answer success(const std::string& result) {
    return {R"({"status":"success","result":)" + result + "}"};
}

Answer api_error(int code, const std::string& message) {
    return {R"({"status":"error","error":{"error_code":)" + std::to_string(code) + R"(,"error_message":")" +
            message + R"("}})"};
}

Answer broken() {
    Answer a;
    a.broken = true;
    return a;
}

// page_of returns a page with plays that have these IDs.
Answer page_of(const std::vector<std::string>& play_ids, const std::string& next_cursor = "") {
    std::string plays;
    for (const auto& id : play_ids) {
        plays += (plays.empty() ? "" : ",") + (R"({"play_id":")" + id + R"(","results":[{"title":"T"}]})");
    }
    return success(R"({"plays":[)" + plays + R"(],"next_cursor":)" +
                   (next_cursor.empty() ? "null" : "\"" + next_cursor + "\"") + "}");
}

// Api is a client and its server, which gives the answers one after another,
// and then the last one again and again.
struct Api {
    std::mutex             mutex;
    std::vector<Answer>    answers;
    std::size_t            count = 0; // of the requests
    std::string            asked_since;
    std::string            tokens_sent;
    std::atomic<int>       delay_ms{0}; // before each answer
    audd::AudD             client;
    audd_test::LocalServer server; // the last member: it stops before the others are gone

    explicit Api(std::vector<Answer> a, audd::ClientConfig config = {})
        : answers(std::move(a)), client("t", quick(std::move(config))) {
        server.srv.Post("/(getStreamPlays|getStreamReport)/",
                         [this](const httplib::Request& req, httplib::Response& res) { answer(req, res); });
        // httplib always sends a content type: "none" is taken out here, and "empty" loses its value.
        server.srv.set_post_routing_handler([](const httplib::Request&, httplib::Response& res) {
            const std::string type = res.get_header_value("Content-Type");
            if (type != "none" && type != "empty") return;
            res.headers.erase("Content-Type");
            if (type == "empty") res.headers.emplace("Content-Type", "");
        });
        server.start();
        REQUIRE(server.port != 0);
        client.internal()->api_base = server.base();
    }

    // asked returns the requests since the last call of asked(), one per line:
    // the method and the form fields without the token.
    std::string asked() {
        std::lock_guard<std::mutex> lock(mutex);
        return std::exchange(asked_since, "");
    }
    std::string tokens() {
        std::lock_guard<std::mutex> lock(mutex);
        return tokens_sent;
    }

    static audd::ClientConfig quick(audd::ClientConfig config) {
        config.backoff_factor = milliseconds(1);
        return config;
    }

    void answer(const httplib::Request& req, httplib::Response& res) {
        std::this_thread::sleep_for(milliseconds(delay_ms.load()));
        std::lock_guard<std::mutex> lock(mutex);
        const Answer& a = answers[std::min(count++, answers.size() - 1)];
        asked_since += req.path.substr(1, req.path.size() - 2);
        for (const auto& field : req.params) {
            if (field.first == "api_token") tokens_sent += field.second + " ";
            else asked_since += " " + field.first + "=" + field.second;
        }
        asked_since += "\n";
        res.status = a.status;
        if (!a.content_disposition.empty()) res.set_header("Content-Disposition", a.content_disposition);
        if (a.broken) {
            res.set_content_provider(10, "application/json",
                                     [](std::size_t, std::size_t, httplib::DataSink&) { return false; });
        } else {
            res.set_content(a.body, a.content_type.empty() ? "none" : a.content_type);
        }
    }
};

// ids returns the IDs of all the plays.
std::string ids(const audd::StreamPlays& plays) {
    std::string out;
    for (const auto& play : plays) out += play.play_id + " ";
    return out;
}

// thrown_by returns the error of the API that `call` throws.
audd::AudDApiError thrown_by(const std::function<void()>& call) {
    try {
        call();
    } catch (const audd::AudDApiError& e) {
        return e;
    }
    FAIL("no AudDApiError");
    return audd::AudDApiError(0, "", 0, "");
}

// The four methods, each with an answer for it.
struct Call {
    std::string                               name;
    Answer                                    answer;
    std::function<void(audd::StreamsClient&)> run;
};
const std::vector<Call> kCalls = {
    {"plays", page_of({}), [](audd::StreamsClient& streams) { ids(streams.plays()); }},
    {"plays_page", page_of({}), [](audd::StreamsClient& streams) { streams.plays_page(); }},
    {"report", success(R"({"rows":[]})"), [](audd::StreamsClient& streams) { streams.report(kFrom, kTo); }},
    {"report_file", {"x", "text/csv"},
     [](audd::StreamsClient& streams) { streams.report_file(kFrom, kTo, "csv"); }},
};

} // namespace

// ---------- one page of plays ----------

TEST_CASE("plays_page returns typed plays") {
    const std::string fixture = read_fixture("getStreamPlays.json");
    const json result = json::parse(fixture)["result"];
    Api api({{fixture}});
    audd::StreamPlaysPageOptions opts;
    opts.radio_ids = {7, 8};
    opts.from_time = kFrom;
    opts.to_time   = kTo;
    opts.order     = "desc";
    opts.limit     = 3;
    const audd::StreamPlaysPage page = api.client.streams().plays_page(opts);
    CHECK(api.asked() ==
          "getStreamPlays from_time=1797724800 limit=3 order=desc radio_id=7,8 to_time=1797811200\n");
    CHECK(page.next_cursor == result["next_cursor"].get<std::string>());
    CHECK(page.extras.empty());
    CHECK(json::parse(page.raw_response) == result);
    REQUIRE(page.plays.size() == 3);

    const audd::StreamPlay& first = page.plays[0];
    CHECK(first.play_id == "pl_47960ecf3bd0259a");
    CHECK(first.start_time == 1797762703);
    CHECK(first.radio_id == 7);
    CHECK(first.timestamp == "2026-12-20 10:31:43");
    CHECK(first.play_length == 111);
    CHECK(first.song.score == 100);
    CHECK(first.song.artist == "Alan Walker, A$AP Rocky");
    CHECK(first.song.title == "Live Fast (PUBGM)");
    CHECK(first.song.song_link == "https://lis.tn/LiveFastPUBGM");
    CHECK(first.alternatives.empty());
    CHECK(first.extras.empty());
    CHECK(json::parse(first.raw_response) == result["plays"][0]);

    const audd::StreamPlay& second = page.plays[1]; // callbacks "before": no length
    CHECK(second.radio_id == 8);
    CHECK(second.play_length == 0);
    CHECK(second.song.isrc == "NOG841903010");
    CHECK(second.song.upc == "886447859193");

    const audd::StreamPlay& third = page.plays[2]; // from the account's own catalog
    CHECK(third.play_id == "pl_5e21bb07c96f3a48");
    CHECK(third.song.audio_id == 146);
    CHECK(third.song.artist.empty());
}

TEST_CASE("plays_page sends only what was given") {
    Api api({page_of({})});
    const auto page = api.client.streams().plays_page();
    CHECK(api.asked() == "getStreamPlays\n");
    CHECK(page.plays.empty());
    CHECK(page.next_cursor.empty());

    audd::StreamPlaysPageOptions opts;
    opts.cursor = "abc";
    api.client.streams().plays_page(opts);
    CHECK(api.asked() == "getStreamPlays cursor=abc\n");

    opts.limit = 5;
    api.client.streams().plays_page(opts);
    CHECK(api.asked() == "getStreamPlays cursor=abc limit=5\n");
}

TEST_CASE("a play works wherever a callback match does") {
    Api api({success(R"({"plays":[{"play_id":"pl_1","start_time":4102444800,"results":[
        {"artist":"A","title":"T"},{"artist":"Somebody Else","title":"Cover"}]}]})")});
    const auto page = api.client.streams().plays_page();
    REQUIRE(page.plays.size() == 1);
    const audd::StreamPlay& play = page.plays[0];
    CHECK(play.start_time == 4102444800);

    const audd::StreamCallbackMatch& match = play;
    CHECK(match.song.artist == "A");
    REQUIRE(match.alternatives.size() == 1);
    CHECK(match.alternatives[0].artist == "Somebody Else");

    const audd::CallbackEvent event = play;
    REQUIRE(audd::is_match(event));
    CHECK(audd::match_or_null(event)->song.title == "T");
}

TEST_CASE("wrong types in a page of plays") {
    Api api({success(R"({"plays":["no play",
        {"play_id":5,"start_time":"1797762703","radio_id":"7","timestamp":1,"play_length":"long",
         "results":["no song",{"score":"87","artist":50,"title":["x"]}],"new_field":[1]},
        null,{"play_id":"pl_1","results":"none"}],"next_cursor":8,"more":true})")});
    const auto page = api.client.streams().plays_page();
    CHECK(page.next_cursor == "8");
    CHECK(json(page.extras).dump() == R"({"more":true})");
    REQUIRE(page.plays.size() == 2);

    const audd::StreamPlay& odd = page.plays[0];
    CHECK(odd.play_id == "5");
    CHECK(odd.start_time == 1797762703);
    CHECK(odd.radio_id == 7);
    CHECK(odd.timestamp == "1");
    CHECK(odd.play_length == 0);
    CHECK(odd.song.score == 87);
    CHECK(odd.song.artist == "50");
    CHECK(odd.song.title.empty());
    CHECK(odd.alternatives.empty());
    CHECK(json(odd.extras).dump() == R"({"new_field":[1]})");

    CHECK(page.plays[1].play_id == "pl_1"); // without a song, but still a play
    CHECK(page.plays[1].song.title.empty());
    CHECK(page.plays[1].alternatives.empty());
}

TEST_CASE("a result that is no page has no plays") {
    for (const std::string result : {"null", "[]", "{}", R"({"plays":"none","next_cursor":null})",
                                     R"({"plays":{"a":{}},"next_cursor":""})"}) {
        CAPTURE(result);
        Api api({success(result)});
        const auto page = api.client.streams().plays_page();
        CHECK(page.plays.empty());
        CHECK(page.next_cursor.empty());
        CHECK(ids(api.client.streams().plays()).empty());
        CHECK(api.asked() == "getStreamPlays\ngetStreamPlays limit=100 order=asc\n");
    }
}

TEST_CASE("the errors of getStreamPlays") {
    Api api({{read_fixture("error_612_range_too_long.json")},
             api_error(904, "Getting stream plays failed: not available with your api_token."),
             {"<html>Bad Gateway</html>", "text/html", "", 502},
             {"<html>Sign in to this network</html>", "text/html"}});
    const auto call = [&] { api.client.streams().plays_page(); };
    const auto too_long = thrown_by(call);
    CHECK(too_long.error_code == 612);
    CHECK(too_long.category() == ErrorCategory::InvalidRequest);
    CHECK(too_long.message.find("at most 92 days") != std::string::npos);
    CHECK(thrown_by(call).category() == ErrorCategory::Subscription);
    CHECK(thrown_by(call).http_status == 502);
    CHECK_THROWS_AS(call(), audd::AudDSerializationError);
}

// ---------- times and streams ----------

TEST_CASE("times are sent as whole seconds, rounded down") {
    struct Case {
        system_clock::time_point time;
        std::string              sent;
    };
    const std::vector<Case> cases = {
        {at(kStart) + milliseconds(999), "1797724800"},
        {system_clock::from_time_t(static_cast<std::time_t>(kStart)), "1797724800"},
        {at(0), "0"},
        {at(0) - milliseconds(1), "-1"},
        {at(-1), "-1"},
        {at(-1) - milliseconds(999), "-2"},
    };
    Api api({page_of({})});
    for (const auto& c : cases) {
        CAPTURE(c.sent);
        audd::StreamPlaysPageOptions opts;
        opts.from_time = c.time;
        api.client.streams().plays_page(opts);
        CHECK(api.asked() == "getStreamPlays from_time=" + c.sent + "\n");
        opts.from_time.reset();
        opts.to_time = c.time;
        api.client.streams().plays_page(opts);
        CHECK(api.asked() == "getStreamPlays to_time=" + c.sent + "\n");
    }

    const auto from = at(-1) - milliseconds(1), to = at(5) + milliseconds(999);
    audd::StreamPlaysOptions opts;
    opts.from_time = from;
    opts.to_time   = to;
    ids(api.client.streams().plays(opts));
    CHECK(api.asked() == "getStreamPlays from_time=-2 limit=100 order=asc to_time=5\n");
    api.client.streams().report(from, to);
    CHECK(api.asked() == "getStreamReport from_time=-2 to_time=5\n");
    CHECK_THROWS_AS(api.client.streams().report_file(from, to, "csv"), audd::AudDSerializationError);
    CHECK(api.asked() == "getStreamReport format=csv from_time=-2 to_time=5\n");
}

#if __cplusplus >= 202002L
TEST_CASE("a date of C++20 is a time") {
    using namespace std::chrono;
    Api api({page_of({})});
    audd::StreamPlaysPageOptions opts;
    opts.from_time = sys_days{2026y / December / 20};
    api.client.streams().plays_page(opts);
    CHECK(api.asked() == "getStreamPlays from_time=1797724800\n");
}
#endif

TEST_CASE("an empty list of streams is refused when the method is called") {
    Api api({page_of({})});
    auto& streams = api.client.streams();
    const std::vector<std::int64_t> none;
    audd::StreamPlaysOptions plays;
    plays.radio_ids = none;
    audd::StreamPlaysPageOptions page;
    page.radio_ids = none;
    audd::StreamReportOptions report;
    report.radio_ids = none;
    CHECK_THROWS_WITH_AS(streams.plays(plays),
                         "audd: radio_ids is empty; leave it out to ask for all of your streams",
                         std::invalid_argument);
    CHECK_THROWS_AS(streams.plays_page(page), std::invalid_argument);
    CHECK_THROWS_AS(streams.report(kFrom, kTo, report), std::invalid_argument);
    CHECK_THROWS_AS(streams.report_file(kFrom, kTo, "csv", report), std::invalid_argument);
    CHECK_THROWS_AS(streams.plays_page_async(page).get(), std::invalid_argument);
    CHECK(api.asked().empty());
}

TEST_CASE("extra parameters are sent with every request, and the typed ones win") {
    Api api({page_of({"pl_1"}, "one"), page_of({"pl_2"}, "two"), page_of({}), page_of({}), page_of({}),
             success(R"({"rows":[]})"), {"x", "text/csv"}});
    auto& streams = api.client.streams();

    audd::StreamPlaysOptions plays;
    plays.extra_parameters = {{"from_time", "1"}, {"limit", "5"},    {"new", "1"},
                              {"order", "desc"},  {"radio_id", "9"}, {"to_time", "2"}};
    plays.radio_ids = {7};
    plays.to_time   = kTo;
    ids(streams.plays(plays));
    // The cursor stands for the streams, the times and the order: other values next to it are an error of the API.
    CHECK(api.asked() ==
          "getStreamPlays from_time=1 limit=100 new=1 order=asc radio_id=7 to_time=1797811200\n"
          "getStreamPlays cursor=one limit=100 new=1\ngetStreamPlays cursor=two limit=100 new=1\n");
    plays.radio_ids.reset();
    plays.from_time = kFrom;
    ids(streams.plays(plays));
    CHECK(api.asked() ==
          "getStreamPlays from_time=1797724800 limit=100 new=1 order=asc radio_id=9 to_time=1797811200\n");

    audd::StreamPlaysPageOptions page;
    page.extra_parameters = plays.extra_parameters;
    page.order  = "asc";
    page.limit  = 3;
    page.cursor = "abc";
    streams.plays_page(page);
    CHECK(api.asked() == "getStreamPlays cursor=abc from_time=1 limit=3 new=1 order=asc radio_id=9 to_time=2\n");

    audd::StreamReportOptions report;
    report.extra_parameters = {{"format", "json"}, {"from_time", "1"}, {"group_by", "day"},
                               {"new", "1"},       {"radio_id", "9"},  {"timezone", "Asia/Tokyo"}};
    report.group_by = {"song"};
    report.timezone = "Europe/Berlin";
    streams.report(kFrom, kTo, report);
    CHECK(api.asked() == "getStreamReport format=json from_time=1797724800 group_by=song new=1 radio_id=9 "
                         "timezone=Europe/Berlin to_time=1797811200\n");
    streams.report_file(kFrom, kTo, "csv", report);
    CHECK(api.asked() == "getStreamReport format=csv from_time=1797724800 group_by=song new=1 radio_id=9 "
                         "timezone=Europe/Berlin to_time=1797811200\n");
}

// ---------- all the plays ----------

TEST_CASE("plays goes through all the pages") {
    Api api({page_of({"pl_1", "pl_2"}, "one"), page_of({}, "two"), page_of({"pl_3"})});
    audd::StreamPlaysOptions opts;
    opts.radio_ids = {7};
    opts.from_time = kFrom;
    opts.to_time   = kTo;
    opts.page_size = 2;
    const audd::StreamPlays plays = api.client.streams().plays(opts);
    opts = {}; // a later change has no effect
    CHECK(api.asked().empty()); // the first request is sent when the loop begins

    auto it = plays.begin();
    REQUIRE(it != plays.end());
    CHECK(it->play_id == "pl_1");
    CHECK(api.asked() ==
          "getStreamPlays from_time=1797724800 limit=2 order=asc radio_id=7 to_time=1797811200\n");
    ++it;
    CHECK((*it).play_id == "pl_2");
    CHECK(api.asked().empty()); // from the same page
    ++it;
    REQUIRE(it != plays.end()); // an empty page with a cursor isn't the end
    CHECK(it->play_id == "pl_3");
    CHECK(api.asked() == "getStreamPlays cursor=one limit=2\ngetStreamPlays cursor=two limit=2\n");
    ++it;
    CHECK(it == plays.end());
    CHECK(api.asked().empty());
}

TEST_CASE("plays without options leaves the range to the API") {
    const std::string fixture = read_fixture("getStreamPlays.json");
    const std::string cursor = json::parse(fixture)["result"]["next_cursor"].get<std::string>();
    Api api({{fixture}, page_of({})});
    CHECK(ids(api.client.streams().plays()) == "pl_47960ecf3bd0259a pl_1c05a7e2f4b8d913 pl_5e21bb07c96f3a48 ");
    CHECK(api.asked() == "getStreamPlays limit=100 order=asc\ngetStreamPlays cursor=" + cursor + " limit=100\n");

    audd::StreamPlaysOptions opts;
    opts.to_time = kTo;
    CHECK(ids(api.client.streams().plays(opts)).empty());
    CHECK(api.asked() == "getStreamPlays limit=100 order=asc to_time=1797811200\n");
}

TEST_CASE("plays asks for a long range in parts") {
    const std::int64_t end = kStart + 400 * kDay + 5;
    const auto part = [&](int i, const std::string& order) {
        const std::int64_t from = kStart + i * 90 * kDay;
        return "getStreamPlays from_time=" + std::to_string(from) + " limit=100 order=" + order +
               " radio_id=7,8 to_time=" + std::to_string(i == 4 ? end : from + 90 * kDay) + " x=1\n";
    };
    const std::vector<Answer> answers = {page_of({"pl_1"}, "one"), page_of({"pl_2"}), page_of({}),
                                         page_of({"pl_3"}), page_of({"pl_4"}), page_of({"pl_5"})};
    audd::StreamPlaysOptions opts;
    opts.radio_ids = {7, 8};
    opts.from_time = kFrom;
    opts.to_time   = at(end);
    opts.extra_parameters = {{"x", "1"}};

    Api oldest_first(answers);
    CHECK(ids(oldest_first.client.streams().plays(opts)) == "pl_1 pl_2 pl_3 pl_4 pl_5 ");
    CHECK(oldest_first.asked() == part(0, "asc") + "getStreamPlays cursor=one limit=100 x=1\n" + part(1, "asc") +
                                      part(2, "asc") + part(3, "asc") + part(4, "asc"));

    opts.order = "desc";
    Api newest_first(answers);
    CHECK(ids(newest_first.client.streams().plays(opts)) == "pl_1 pl_2 pl_3 pl_4 pl_5 ");
    CHECK(newest_first.asked() == part(4, "desc") + "getStreamPlays cursor=one limit=100 x=1\n" + part(3, "desc") +
                                      part(2, "desc") + part(1, "desc") + part(0, "desc"));
}

TEST_CASE("the parts of a range until now") {
    // Without to_time, the newest part ends when the API says it's now. That
    // part is never short: if the clock here is a bit fast, it would begin in
    // the API's future.
    struct Case {
        std::int64_t     length;
        std::vector<int> starts; // of the parts, in days
    };
    const std::vector<Case> cases = {
        {5, {0}},
        {90 * kDay + 5, {0}},
        {91 * kDay, {0}},
        {91 * kDay + 1, {0, 90}},
        {180 * kDay + 5, {0, 90}},
        {181 * kDay, {0, 90}},
        {181 * kDay + 1, {0, 90, 180}},
    };
    const auto lines = [](const std::string& asked) { return std::count(asked.begin(), asked.end(), '\n'); };
    Api api({page_of({})});
    audd::StreamPlaysOptions opts;
    opts.from_time = system_clock::now() - std::chrono::hours(100 * 24);
    ids(api.client.streams().plays(opts));
    CHECK(lines(api.asked()) == 2);

    auto now = kFrom; // from here on, a clock that only the test moves
    api.client.internal()->now = [&now] { return now; };
    opts.from_time = kFrom;
    for (const auto& c : cases) {
        CAPTURE(c.length);
        now = at(kStart + c.length) + milliseconds(500);
        std::string oldest_first, newest_first;
        for (const int start : c.starts) {
            const std::string from = std::to_string(kStart + start * kDay);
            const std::string to =
                start == c.starts.back() ? "\n" : " to_time=" + std::to_string(kStart + (start + 90) * kDay) + "\n";
            oldest_first += "getStreamPlays from_time=" + from + " limit=100 order=asc" + to;
            newest_first = "getStreamPlays from_time=" + from + " limit=100 order=desc" + to + newest_first;
        }
        opts.order = "asc";
        ids(api.client.streams().plays(opts));
        CHECK(api.asked() == oldest_first);
        opts.order = "desc";
        ids(api.client.streams().plays(opts));
        CHECK(api.asked() == newest_first);
    }

    // It's the clock at the beginning of the loop that counts.
    now = kFrom;
    const auto plays = api.client.streams().plays(opts);
    now = at(kStart + 92 * kDay);
    ids(plays);
    CHECK(lines(api.asked()) == 2);
}

TEST_CASE("a range of more than 100 years is refused when plays is called") {
    const std::int64_t century = 36525 * kDay;
    Api api({page_of({"pl_1"})});
    auto& streams = api.client.streams();
    audd::StreamPlaysOptions opts;
    opts.from_time = kFrom;
    opts.to_time   = at(kStart + century + 1);
    CHECK_THROWS_WITH_AS(streams.plays(opts),
                         "audd: from_time and to_time are more than 100 years apart; "
                         "leave to_time out for \"until now\"",
                         std::invalid_argument);
    opts.from_time = at(kStart - century);
    opts.to_time.reset(); // until now
    api.client.internal()->now = [] { return at(kStart + 1); };
    CHECK_THROWS_AS(streams.plays(opts), std::invalid_argument);
    CHECK(api.asked().empty());

    opts.to_time = kFrom;
    streams.plays(opts).begin();
    CHECK(api.asked() == "getStreamPlays from_time=" + std::to_string(kStart - century) +
                             " limit=100 order=asc to_time=" + std::to_string(kStart - century + 90 * kDay) + "\n");
    opts.order = "desc";
    streams.plays(opts).begin();
    CHECK(api.asked() == "getStreamPlays from_time=" + std::to_string(kStart - 75 * kDay) +
                             " limit=100 order=desc to_time=1797724800\n");

    opts.from_time = kTo; // the wrong way round: the API says so
    CHECK(ids(streams.plays(opts)) == "pl_1 ");
    CHECK(api.asked() == "getStreamPlays from_time=1797811200 limit=100 order=desc to_time=1797724800\n");
}

// ---------- the range and its iterators ----------

using Iterator = audd::StreamPlays::iterator;
static_assert(std::is_same_v<std::iterator_traits<Iterator>::iterator_category, std::input_iterator_tag>);
static_assert(std::is_same_v<std::iterator_traits<Iterator>::value_type, audd::StreamPlay>);
#if defined(__cpp_lib_ranges)
static_assert(std::ranges::input_range<const audd::StreamPlays>);
#endif

TEST_CASE("plays with the algorithms of the standard library") {
    const std::vector<Answer> answers = {page_of({"pl_1", "pl_2"}, "one"), page_of({"pl_3"})};
    Api api(answers);
    const auto plays = api.client.streams().plays();
    const std::vector<audd::StreamPlay> all(plays.begin(), plays.end());
    REQUIRE(all.size() == 3);
    CHECK(all[0].song.title == "T");
    CHECK(all[2].play_id == "pl_3");

    Api again(answers);
    std::vector<audd::StreamPlay> kept;
    for (auto& play : again.client.streams().plays()) kept.push_back(std::move(play));
    REQUIRE(kept.size() == 3);
    CHECK(kept[1].play_id == "pl_2");
    CHECK(kept[1].song.title == "T");
}

TEST_CASE("each loop starts from the beginning") {
    Api api({page_of({"pl_1"}, "one"), page_of({"pl_2"}), page_of({"pl_1"}, "two"), page_of({"pl_2"})});
    const auto plays = api.client.streams().plays();
    CHECK(ids(plays) == "pl_1 pl_2 ");
    CHECK(ids(plays) == "pl_1 pl_2 ");
    CHECK(api.asked() == "getStreamPlays limit=100 order=asc\ngetStreamPlays cursor=one limit=100\n"
                         "getStreamPlays limit=100 order=asc\ngetStreamPlays cursor=two limit=100\n");
}

TEST_CASE("an iterator needs neither the range nor the options") {
    Api api({page_of({"pl_1"}, "one"), page_of({"pl_2"})});
    Iterator it;
    {
        audd::StreamPlaysOptions opts;
        opts.page_size = 1;
        it = api.client.streams().plays(opts).begin();
    }
    ++it;
    CHECK(it->play_id == "pl_2");
    const Iterator copy = it;
    CHECK(copy == it);
    it++;
    CHECK(it == Iterator());
    CHECK(copy != it);
    CHECK(copy->play_id == "pl_2");
    CHECK(api.asked() == "getStreamPlays limit=1 order=asc\ngetStreamPlays cursor=one limit=1\n");
}

TEST_CASE("after an error, the loop can go on where it was") {
    Api api({api_error(19, "Internal error."), page_of({"pl_1"}, "one"), api_error(19, "Internal error."),
             page_of({"pl_2"})});
    const auto plays = api.client.streams().plays();
    CHECK(thrown_by([&] { plays.begin(); }).error_code == 19);
    auto it = plays.begin();
    CHECK(thrown_by([&] { ++it; }).error_code == 19);
    CHECK(it->play_id == "pl_1");
    ++it;
    CHECK(it->play_id == "pl_2");
    CHECK(api.asked() == "getStreamPlays limit=100 order=asc\ngetStreamPlays limit=100 order=asc\n"
                         "getStreamPlays cursor=one limit=100\ngetStreamPlays cursor=one limit=100\n");
}

// ---------- the report ----------

TEST_CASE("report returns typed rows") {
    const std::string fixture = read_fixture("getStreamReport.json");
    Api api({{fixture}});
    audd::StreamReportOptions opts;
    opts.radio_ids = {7, 8};
    opts.group_by  = {"stream", "song", "day"};
    opts.timezone  = "Europe/Berlin";
    const std::vector<audd::StreamReportRow> rows = api.client.streams().report(kFrom, kTo, opts);
    CHECK(api.asked() == "getStreamReport from_time=1797724800 group_by=stream,song,day radio_id=7,8 "
                         "timezone=Europe/Berlin to_time=1797811200\n");
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].radio_id == 7);
    CHECK(rows[0].date == "2026-12-20");
    CHECK(rows[0].artist == "Alan Walker, A$AP Rocky");
    CHECK(rows[0].title == "Live Fast (PUBGM)");
    CHECK(rows[0].album == "Live Fast (PUBGM)");
    CHECK(rows[0].label == "MER Recordings");
    CHECK(rows[0].isrc.empty());
    CHECK_FALSE(rows[0].audio_id.has_value());
    CHECK(rows[0].plays == 14);
    CHECK(rows[0].play_length == 1554);
    CHECK(rows[0].extras.empty());
    CHECK(json::parse(rows[0].raw_response) == json::parse(fixture)["result"]["rows"][0]);
    CHECK(rows[1].audio_id == 146);
    CHECK(rows[1].artist.empty());
    CHECK(rows[2].isrc == "NOG841903010");
    CHECK(rows[2].upc == "886447859193");
    CHECK(rows[2].play_length == 0);
}

TEST_CASE("rows with missing fields and wrong types") {
    Api api({success(R"({"rows":[{"radio_id":"4102444800","date":20261220,"artist":50,"title":["x"],"album":"Album","upc":886447859193,
        "audio_id":"146","plays":"3","play_length":4102444800,"new_field":[1]},"no row",null,{}]})")});
    const auto rows = api.client.streams().report(kFrom, kTo);
    CHECK(api.asked() == "getStreamReport from_time=1797724800 to_time=1797811200\n");
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].radio_id == 4102444800);
    CHECK(rows[0].date == "20261220");
    CHECK(rows[0].artist == "50");
    CHECK(rows[0].title.empty());
    CHECK(rows[0].album == "Album");
    CHECK(rows[0].upc == "886447859193");
    CHECK(rows[0].audio_id == 146);
    CHECK(rows[0].plays == 3);
    CHECK(rows[0].play_length == 4102444800);
    CHECK(json(rows[0].extras).dump() == R"({"new_field":[1]})");
    CHECK(rows[1].radio_id == 0);
    CHECK(rows[1].date.empty());
    CHECK_FALSE(rows[1].audio_id.has_value());
    CHECK(rows[1].plays == 0);
    CHECK(rows[1].play_length == 0);

    for (const std::string result : {"null", "[]", "{}", R"({"rows":{"a":{}}})"}) {
        CAPTURE(result);
        Api odd({success(result)});
        CHECK(odd.client.streams().report(kFrom, kTo).empty());
    }
}

TEST_CASE("a report for more than 92 days is an error of the API") {
    Api api({{read_fixture("error_612_range_too_long.json")}});
    const auto from = at(1), to = at(99999999);
    CHECK(thrown_by([&] { api.client.streams().report(from, to); }).error_code == 612);
    CHECK(api.asked() == "getStreamReport from_time=1 to_time=99999999\n");
    CHECK(thrown_by([&] { api.client.streams().report_file(from, to, "xlsx"); }).category() ==
          ErrorCategory::InvalidRequest);
    CHECK(api.asked() == "getStreamReport format=xlsx from_time=1 to_time=99999999\n");
}

// ---------- the report as a file ----------

TEST_CASE("report_file returns the bytes and the name") {
    const std::string csv = read_fixture("getStreamReport.csv");
    const std::string xlsx("PK\x03\x04\xff\0\r\nmore\0", 13);
    Api api({{csv, "text/csv; charset=utf-8",
              "attachment; filename=\"audd-airplay-20261220-20261220.csv\""},
             {xlsx, "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"}});
    audd::StreamReportOptions opts;
    opts.radio_ids = {7};
    opts.group_by  = {"song"};
    opts.timezone  = "Europe/Berlin";
    const audd::StreamReportFile file = api.client.streams().report_file(kFrom, kTo, "csv", opts);
    CHECK(api.asked() == "getStreamReport format=csv from_time=1797724800 group_by=song radio_id=7 "
                         "timezone=Europe/Berlin to_time=1797811200\n");
    CHECK(file.filename == "audd-airplay-20261220-20261220.csv");
    CHECK(file.content == csv);

    const auto other = api.client.streams().report_file(kFrom, kTo, "xlsx");
    CHECK(api.asked() == "getStreamReport format=xlsx from_time=1797724800 to_time=1797811200\n");
    CHECK(other.filename == "audd-airplay.xlsx");
    CHECK(other.content.size() == 13);
    CHECK(other.content == xlsx);
}

TEST_CASE("the name of a report file has no folder in it") {
    struct Case {
        std::string header;
        std::string name;
    };
    const std::vector<Case> cases = {
        {"attachment; filename=plain.csv", "plain.csv"},
        {"attachment; filename=plain.csv; size=1", "plain.csv"},
        {"attachment; filename=\"with a space.csv\"; size=1", "with a space.csv"},
        {"attachment; filename=\"../../etc/name.csv\"", "name.csv"},
        {"attachment; filename=\"C:\\folder\\name.csv\"", "name.csv"},
        {"attachment; filename=\"..name.csv. \"", "name.csv"},
        {"attachment; filename=\"folder/\"", "audd-airplay.csv"},
        {"attachment; filename=\". ..\"", "audd-airplay.csv"},
        {"attachment; filename=\"\"", "audd-airplay.csv"},
        {"attachment; filename=", "audd-airplay.csv"},
        {"attachment", "audd-airplay.csv"},
    };
    std::vector<Answer> answers;
    for (const auto& c : cases) answers.push_back({"x", "text/csv", c.header});
    Api api(answers);
    for (const auto& c : cases) {
        CAPTURE(c.header);
        CHECK(api.client.streams().report_file(kFrom, kTo, "csv").filename == c.name);
    }
}

TEST_CASE("an answer that is no report file") {
    const std::string error = api_error(904, "not available").body, no_error = success(R"({"rows":[]})").body;
    const std::string csv = "radio_id,artist\r\n";
    struct Case {
        Answer        answer;
        ErrorCategory category;
    };
    const std::vector<Case> cases = {
        {{error}, ErrorCategory::Subscription},
        {{error, "Application/JSON ;charset=utf-8"}, ErrorCategory::Subscription},
        {{error, ""}, ErrorCategory::Subscription},
        {{error, "text/csv", "", 403}, ErrorCategory::Subscription},
        {{no_error}, ErrorCategory::Serialization},
        {{csv}, ErrorCategory::Serialization},
        {{csv, ""}, ErrorCategory::Serialization},
        {{csv, "empty"}, ErrorCategory::Serialization},
        {{"<html>Sign in to this network</html>", "text/html; charset=utf-8"}, ErrorCategory::Serialization},
        {{csv, "text/csv", "", 404}, ErrorCategory::Server},
    };
    for (const auto& c : cases) {
        CAPTURE(c.answer.body);
        CAPTURE(c.answer.content_type);
        CAPTURE(c.answer.status);
        Api api({c.answer});
        bool thrown = false;
        try {
            api.client.streams().report_file(kFrom, kTo, "csv");
        } catch (const audd::AudDError& e) {
            thrown = true;
            CHECK(e.category() == c.category);
            if (const auto* unreadable = dynamic_cast<const audd::AudDSerializationError*>(&e)) {
                CHECK(unreadable->raw_text == c.answer.body);
            }
        }
        CHECK(thrown);
    }
}

// ---------- how the requests are sent ----------

TEST_CASE("plays and reports are asked for again when the connection fails") {
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        Api api({broken(), call.answer});
        CHECK_NOTHROW(call.run(api.client.streams()));
        const std::string asked = api.asked();
        CHECK(std::count(asked.begin(), asked.end(), '\n') == 2);
    }
    Api api({broken()});
    api.client.internal()->config.max_attempts   = 2;
    api.client.internal()->config.backoff_factor = milliseconds(700);
    const auto begin = std::chrono::steady_clock::now();
    CHECK_THROWS_AS(api.client.streams().plays_page(), audd::AudDConnectionError);
    CHECK(std::chrono::steady_clock::now() - begin >= milliseconds(700));
    CHECK(api.asked() == "getStreamPlays\ngetStreamPlays\n");
}

TEST_CASE("plays and reports have time limits of their own") {
    // The API gives up after 1 minute for plays and after 2 minutes for a report.
    audd::AudD client("t");
    CHECK(client.internal()->plays_timeout == seconds(90));
    CHECK(client.internal()->report_timeout == seconds(150));

    audd::ClientConfig config;
    config.max_attempts = 1;
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        config.standard_timeout = milliseconds(1); // doesn't cut these calls off
        Api api({call.answer}, config);
        api.delay_ms = 100;
        auto& streams = api.client.streams();
        auto* internal = api.client.internal();
        const bool report = call.name.find("report") == 0;
        auto& own   = report ? internal->report_timeout : internal->plays_timeout;
        auto& other = report ? internal->plays_timeout : internal->report_timeout;
        other = milliseconds(1);
        CHECK_NOTHROW(call.run(streams));
        own = milliseconds(20);
        CHECK_THROWS_AS(call.run(streams), audd::AudDConnectionError);
        internal->config.standard_timeout = seconds(60); // a longer one counts
        CHECK_NOTHROW(call.run(streams));
    }
}

TEST_CASE("the time limit is for each attempt") {
    audd::ClientConfig config;
    config.standard_timeout = milliseconds(1);
    Api api({broken(), broken(), page_of({"pl_1"})}, config);
    api.delay_ms = 700;
    api.client.internal()->plays_timeout = seconds(2);
    CHECK(api.client.streams().plays_page().plays.size() == 1);
}

TEST_CASE("plays and reports are sent like the other stream calls") {
    CHECK(audd::AudD("t").internal()->api_base == "https://api.audd.io");

    int events = 0;
    std::string warning;
    audd::ClientConfig config;
    config.on_event       = [&](const audd::AudDEvent&) { ++events; };
    config.on_deprecation = [&](const std::string& message) { warning = message; };
    for (const auto& call : kCalls) {
        CAPTURE(call.name);
        Answer answer = call.answer;
        const bool is_json = answer.content_type == "application/json";
        if (is_json) answer.body.insert(1, R"("warning":{"error_code":51,"error_message":"old"},)");
        warning.clear();
        Api api({answer}, config);
        call.run(api.client.streams());
        CHECK(api.tokens() == "t ");
        CHECK(warning == (is_json ? "old" : ""));
    }
    CHECK(events == 0);

    Api api({page_of({"pl_1"}, "one"), page_of({"pl_2"})});
    auto it = api.client.streams().plays().begin();
    api.client.set_api_token("new"); // for the next page
    ++it;
    CHECK(api.tokens() == "t new ");
}

TEST_CASE("the async twins") {
    Api api({{read_fixture("getStreamPlays.json")},
             {read_fixture("getStreamReport.json")},
             {"x", "text/csv", "attachment; filename=\"a.csv\""}});
    auto& streams = api.client.streams();
    audd::StreamPlaysPageOptions page;
    page.limit = 3;
    auto plays = streams.plays_page_async(page);
    CHECK(plays.wait_for(seconds(30)) == std::future_status::ready); // it runs by itself
    CHECK(plays.get().plays.size() == 3);
    CHECK(api.asked() == "getStreamPlays limit=3\n");
    audd::StreamReportOptions report;
    report.timezone = "Europe/Berlin";
    auto rows = streams.report_async(kFrom, kTo, report);
    CHECK(rows.wait_for(seconds(30)) == std::future_status::ready);
    CHECK(rows.get().size() == 3);
    CHECK(api.asked() == "getStreamReport from_time=1797724800 timezone=Europe/Berlin to_time=1797811200\n");
    auto saved = streams.report_file_async(kFrom, kTo, "csv", report);
    CHECK(saved.wait_for(seconds(30)) == std::future_status::ready);
    const audd::StreamReportFile file = saved.get();
    CHECK(file.filename == "a.csv");
    CHECK(file.content == "x");
    CHECK(api.asked() ==
          "getStreamReport format=csv from_time=1797724800 timezone=Europe/Berlin to_time=1797811200\n");
}
