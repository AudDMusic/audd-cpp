# audd-cpp

[![Powered by AudD](https://img.shields.io/badge/Music_Recognition-AudD_API-2a4eef)](https://audd.io)
[![CI](https://github.com/AudDMusic/audd-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/AudDMusic/audd-cpp/actions/workflows/ci.yml)

Official C++ SDK for [music recognition API](https://audd.io): identify music from a short audio clip, a long audio file, or a live stream.

The API itself is so simple that it can easily be used even without an SDK: [docs.audd.io](https://docs.audd.io).

## Hello, AudD

Requires a C++17 compiler and libcurl (Ubuntu: `apt install libcurl4-openssl-dev`; Windows: `vcpkg install curl`; macOS already has it). Add the SDK to your CMake project:

```cmake
# CMakeLists.txt
include(FetchContent)
FetchContent_Declare(audd
    GIT_REPOSITORY https://github.com/AudDMusic/audd-cpp.git
    GIT_TAG        v1.6.0
)
FetchContent_MakeAvailable(audd)
target_link_libraries(your_app PRIVATE audd::audd)
```

On Windows, pass vcpkg's toolchain file to CMake, so that it finds libcurl: `-DCMAKE_TOOLCHAIN_FILE=C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake`.

To install it once for every project instead:

```sh
git clone --branch v1.6.0 https://github.com/AudDMusic/audd-cpp.git
cmake -S audd-cpp -B audd-cpp/build
cmake --build audd-cpp/build
sudo cmake --install audd-cpp/build
```

Then use `find_package(audd CONFIG REQUIRED)` in place of the `FetchContent` lines.

Get your API token at [dashboard.audd.io](https://dashboard.audd.io). The first 300 requests are free.

Identify a song hosted at a URL:

```cpp
#include <iostream>
#include <audd/audd.hpp>

int main() {
    audd::AudD client("your-api-token"); // get a real token at dashboard.audd.io

    try {
        auto result = client.recognize("https://audd.tech/example.mp3");
        if (!result) {
            std::cout << "no match\n";
            return 0;
        }
        std::cout << result->artist << " - " << result->title << "\n";
    } catch (const audd::AudDError& e) {
        std::cerr << e.what() << "\n"; // e.g. "[#900] ..." for an invalid token
        return 1;
    }
}
```

Identify a song from a local file path:

```cpp
auto result = client.recognize(audd::SourceFilePath{"/path/to/clip.mp3"});
```

`recognize()` accepts a `std::string` (auto-classified as URL or file path), a `std::filesystem::path`, an explicit `audd::SourceUrl` / `audd::SourceFilePath`, or an `audd::SourceBytes` carrying raw audio bytes.

For longer audio files, use `recognize_enterprise()`. Every 12 seconds of audio scanned counts as a request, so set `opts.limit`, the most 12-second chunks to recognize, while you try it out:

```cpp
audd::EnterpriseOptions opts;
opts.limit = 1;
for (const auto& m : client.recognize_enterprise(audd::SourceFilePath{"/path/to/long-recording.mp3"}, opts)) {
    std::cout << m.start_seconds.value_or(0) << "s: " << m.artist << " - " << m.title << "\n";
}
```

Each `EnterpriseMatch` carries the same core tags plus `score`, `isrc`, `upc`, and `start_seconds` / `end_seconds` — where the match plays in your file, in seconds. These are precise because the SDK requests accurate offsets by default; pass `opts.accurate_offsets = false` to turn that off. If the response doesn't say where the song ends, `end_seconds` is `std::nullopt`. Behind them, `start_offset` / `end_offset` are the raw fragment-relative milliseconds. Access to `isrc`, `upc`, and `score` requires a Startup plan or higher — [contact us](mailto:api@audd.io) for enterprise features. A match from your [custom catalog](#custom-catalog-advanced) carries `audio_id` instead of artist/title; check `m.is_custom_match()` and read `*m.audio_id`.

Every blocking method has an `_async` twin returning `std::future`: `recognize_async`, `recognize_enterprise_async`, `streams().add_async`, etc. Reach for the future-based form when you want non-blocking dispatch from a UI thread or want to fan out concurrent calls. Keep the `AudD` client alive until every future has completed — the async work borrows the client. The same applies to `streams().longpoll(...)`: keep the client alive until the poll is stopped.

The library is single-target (`audd::audd`); link it and `#include <audd/audd.hpp>`. On Windows, it's a static library unless you set `AUDD_BUILD_SHARED` to `ON`.

## Authentication

Pass your token to the constructor:

```cpp
audd::AudD client("your-api-token");
```

Or leave it empty and the SDK reads the `AUDD_API_TOKEN` environment variable:

```cpp
// AUDD_API_TOKEN=your-token ...
audd::AudD client("");
```

Get a real token at [dashboard.audd.io](https://dashboard.audd.io). The public `"test"` token works for a quick try without signing up, capped at 10 requests/day.

For long-running services that pull tokens from a secret manager and need to swap them without restarting:

```cpp
client.set_api_token(new_token);
```

In-flight requests continue with the previous token; subsequent ones use the new value.

If you'd rather fail fast at construction time when no token is configured, use `audd::AudD::strict("")`, which throws `audd::AudDMissingApiTokenError`.

## What you get back

By default `recognize()` returns the core tags plus AudD's universal song link — no metadata-block opt-in needed:

```cpp
auto result = client.recognize("https://audd.tech/example.mp3");
if (!result) return; // no match

std::cout << result->artist << " - " << result->title << "\n";
std::cout << "Album:     " << result->album << "\n";
std::cout << "Released:  " << result->release_date << "\n";
std::cout << "Label:     " << result->label << "\n";
std::cout << "AudD song: " << result->song_link << "\n"; // links into every provider

// Helpers driven off song_link — work without any return-metadata opt-in:
std::cout << "Cover art:  " << result->thumbnail_url() << "\n";
std::cout << "On Spotify: " << result->streaming_url(audd::StreamingProvider::Spotify) << "\n";
for (const auto& [provider, url] : result->streaming_urls()) {
    std::cout << "  " << audd::streaming_provider_name(provider) << " -> " << url << "\n";
}
```

All texts are UTF-8, also the paths of files. On Windows, call `SetConsoleOutputCP(CP_UTF8)` from `windows.h` before you print them to the console.

If you need provider-specific metadata blocks, opt in per call. Request only what you need — each provider you ask for adds latency:

```cpp
audd::RecognizeOptions opts;
opts.return_metadata = {"apple_music", "spotify"};
auto result = client.recognize("https://audd.tech/example.mp3", opts);
if (!result) return; // no match

if (result->apple_music) std::cout << "Apple Music: " << result->apple_music->url << "\n";
if (result->spotify)     std::cout << "Spotify URI: " << result->spotify->uri << "\n";
std::cout << "Preview: " << result->preview_url() << "\n"; // first across requested providers; "" if none
```

Valid `return_metadata` values: `apple_music`, `spotify`, `deezer`, `musicbrainz`. The metadata-block fields are `std::optional<...>`; `musicbrainz` is a `std::vector<...>`.

### Reading additional metadata

`result->extras` is a `std::map<std::string, nlohmann::json>` of every server field outside the typed surface; `result->raw_response` is the original JSON string. Use them to read additional fields the SDK doesn't surface as typed properties:

```cpp
if (auto it = result->extras.find("song_length"); it != result->extras.end()) {
    int seconds = it->second.get<int>();
    std::cout << "song length: " << seconds << "\n";
}

// Same channel exists on every metadata block:
if (result->apple_music) {
    if (auto it = result->apple_music->extras.find("genreNames"); it != result->apple_music->extras.end()) {
        auto genres = it->second.get<std::vector<std::string>>();
    }
}
```

For sending arbitrary form fields the typed parameters don't cover, set the `extra_parameters` map on the options struct:

```cpp
audd::RecognizeOptions opts;
opts.return_metadata = {"apple_music"};
opts.extra_parameters = {{"my_custom_flag", "1"}};
auto result = client.recognize(source, opts);
```

Typed parameters win on collision.

## Errors

Every error from the API or the network derives from `audd::AudDError`. A mistake in the arguments themselves throws `std::invalid_argument`: a `recognize()` string that is neither an `http(s)://` URL nor an existing file, a file that can't be opened, or an empty token passed to `set_api_token()`. Discriminate `AudDError` by category:

```cpp
try {
    auto result = client.recognize(source);
    // ...
} catch (const audd::AudDError& e) {
    switch (e.category()) {
        case audd::ErrorCategory::Authentication:
            // 900 / 901 / 903 — token problems
            break;
        case audd::ErrorCategory::Quota:
            // 902 — quota exceeded
            break;
        case audd::ErrorCategory::InvalidAudio:
            // 300 / 400 / 500 — audio is the problem
            break;
        case audd::ErrorCategory::RateLimit:
            // 611 / 613 / 614 — back off and retry
            break;
        case audd::ErrorCategory::Server:
            // 5xx, non-JSON gateway responses
            break;
        default:
            std::cerr << "audd: " << e.what() << "\n";
    }
}
```

For the underlying numeric code, message, and request ID, catch the typed error:

```cpp
try { ... }
catch (const audd::AudDApiError& e) {
    std::cerr << "[#" << e.error_code << "] " << e.message
              << " (request_id=" << e.request_id << ")\n";
}
```

Categories: `Authentication`, `Quota`, `Subscription`, `CustomCatalogAccess`, `InvalidRequest`, `InvalidAudio`, `RateLimit`, `StreamLimit`, `NotReleased`, `Blocked`, `NeedsUpdate`, `Server`, `Connection`, `Serialization`.

## Configuration

```cpp
audd::ClientConfig cfg;
cfg.max_attempts        = 5;                         // default 3
cfg.backoff_factor      = std::chrono::seconds(1);   // default 500 ms
cfg.standard_timeout    = std::chrono::minutes(2);   // default 60 s
cfg.enterprise_timeout  = std::chrono::hours(2);     // default 1 h
cfg.on_event = [](const audd::AudDEvent& e) {
    // see Observability
};
cfg.on_deprecation = [](const std::string& msg) {
    // server-side soft-deprecation warnings (code 51) land here
    std::cerr << "audd-deprecation: " << msg << "\n";
};
audd::AudD client("your-api-token", cfg);
```

A call is tried again when no connection could be made (DNS, TCP, TLS), up to `max_attempts` times in all, with exponential backoff. After a timeout, or when the connection breaks after the audio was sent, a recognition isn't sent again, because the server may already have it. HTTP errors aren't retried. Calls that only read, such as `streams().list()`, are tried again after any network failure. With `cfg.max_attempts = 1`, every call is sent once.

An attempt to get [past plays](#past-plays-and-airplay-reports) or an answer about the [custom catalog](#custom-catalog-advanced) can take 90 seconds, one to get an airplay report 150, and an upload to the custom catalog 5 minutes. If `cfg.standard_timeout` is longer, it counts instead.

## Observability

`cfg.on_event` receives a structured `AudDEvent` for every `Request` / `Response` / `Exception` on the wire — method/URL/status/elapsed/request_id, no api_token, no body bytes:

```cpp
cfg.on_event = [](const audd::AudDEvent& e) {
    std::cout << "audd "
              << (e.kind == audd::AudDEvent::Kind::Request ? "req" :
                  e.kind == audd::AudDEvent::Kind::Response ? "rsp" : "exc")
              << " " << e.method << " " << e.http_status
              << " " << e.elapsed.count() << "ms "
              << "req_id=" << e.request_id << "\n";
};
```

Hook errors are swallowed by the SDK — observability never breaks the request path.

## Streams

Stream recognition turns AudD into a continuous monitor for an audio stream (internet radio, Twitch, YouTube live, raw HLS/Icecast) and notifies you for every recognized song. Set up streams once, then receive matches via a callback URL, poll for them, or [read the plays later](#past-plays-and-airplay-reports).

```cpp
auto& streams = client.streams();

// 1. Tell AudD where to POST recognition results for your account.
audd::SetCallbackUrlOptions opts;
opts.return_metadata = {"apple_music", "spotify"};
streams.set_callback_url("https://your.app/audd/callback", opts);

// 2. Add streams to monitor. radio_id is any integer you choose.
audd::AddStreamRequest stream;
stream.url      = "https://example.com/radio.m3u8";
stream.radio_id = 1;
streams.add(stream);

stream.url      = "twitch:somechannel";
stream.radio_id = 2;
streams.add(stream);

// 3. Inspect what you have configured.
for (const auto& s : streams.list()) {
    std::cout << s.radio_id << " " << s.url << " running=" << s.stream_running << "\n";
}
```

Inside your callback receiver, parse the POST body into a typed event:

```cpp
// Call this with the body of each POST, then answer 200 OK.
void on_callback(const std::string& body) {
    try {
        auto event = audd::handle_callback(body);
        if (const auto* match = audd::match_or_null(event)) {
            std::cout << match->song.artist << " - " << match->song.title << "\n";
        } else if (const auto* notification = audd::notification_or_null(event)) {
            std::cout << "notification: " << notification->notification_message << "\n";
        }
    } catch (const audd::AudDError& e) {
        std::cerr << e.what() << "\n"; // not a callback
    }
}
```

Answer `200 OK` to every POST on the callback path, and log a body you can't read: a callback that gets another status is [put in a queue and sent again](https://docs.audd.io/streams#using-callbacks).

A match is one play of a song. `match->song` is the top match; `match->alternatives` can have other candidates for the same play, sometimes with a different artist or title.

The event is a `std::variant<StreamCallbackMatch, StreamCallbackNotification>`, so `std::visit` works as well. For a body that isn't in a `std::string`, call `audd::parse_callback(data, length)`.

See [`examples/streams_callback_handler.cpp`](./examples/streams_callback_handler.cpp) (using cpp-httplib) and [`examples/streams_setup.cpp`](./examples/streams_setup.cpp) for runnable code.

### Receiving events without a callback URL (longpoll)

If hosting a callback receiver isn't an option, longpoll for events from the client side. The poll exposes three asynchronous streams — matches, notifications, and a single terminal error — consumable in three ways.

**Callback-style** (blocks the calling thread until terminal):

```cpp
int radio_id = 1; // any integer you choose — your handle for this stream
auto poll = client.streams().longpoll(radio_id);

poll.run(
    [](audd::StreamCallbackMatch m) {
        std::cout << "matched: " << m.song.artist << " - " << m.song.title << "\n";
    },
    [](audd::StreamCallbackNotification n) {
        std::cout << "notification: " << n.notification_message << "\n";
    },
    [](std::exception_ptr ep) {
        try { std::rethrow_exception(ep); }
        catch (const std::exception& e) { std::cerr << "longpoll: " << e.what() << "\n"; }
    });
```

`run()` calls the callbacks on the thread that called it, one at a time, in the order the events arrived; an exception thrown from one propagates out of `run()`.

**Blocking pull** (one event at a time, your own loop):

```cpp
auto poll = client.streams().longpoll(category);
while (auto m = poll.next_match()) {
    std::cout << m->song.artist << " - " << m->song.title << "\n";
}
```

**Future-based** (non-blocking dispatch):

```cpp
auto fut = poll.next_match_async();
// ... do other work ...
auto m = fut.get(); // std::optional<StreamCallbackMatch>; nullopt = stream closed
```

Each request asks only for events newer than the newest one already received. The poll keeps going through network failures and HTTP 5xx, waiting before the next try (1 second at first, doubling up to 30); pass `on_transient_error` to see those failures:

```cpp
audd::LongpollOptions opts;
opts.on_transient_error = [](std::exception_ptr ep) { // runs on the poll's own thread
    try { std::rethrow_exception(ep); }
    catch (const std::exception& e) { std::cerr << "longpoll retrying: " << e.what() << "\n"; }
};
auto poll = client.streams().longpoll(radio_id, opts);
```

The terminal error is reserved for requests the server rejects: for example, an `opts.timeout_seconds` outside 1–120 (it sets how long the server holds each request open; default 50) ends the poll with an `audd::AudDInvalidRequestError` carrying the server's message. `poll.close()`, or the poll going out of scope, stops it within about a second, even while a request is waiting.

`audd::derive_longpoll_category(token, radio_id)` is also available as a free function — useful for computing categories on a server and shipping them to a frontend without leaking the api_token. The longpoll requests themselves never carry the token, so a client constructed without one can poll such a category: `audd::AudD consumer(""); auto poll = consumer.streams().longpoll(category);`.

### Past plays and airplay reports

AudD stores the plays of your streams for 13 months, so you can also read them later, without a server of your own. `streams.plays()` goes through all the plays in a time range:

```cpp
const auto start = std::chrono::system_clock::from_time_t(1797724800); // December 20, 2026, 00:00 UTC
const auto end   = start + std::chrono::hours(7 * 24);

audd::StreamPlaysOptions opts;
opts.radio_ids = {42};
opts.from_time = start;
opts.to_time   = end;
for (const auto& play : streams.plays(opts)) {
    std::cout << play.timestamp << " " << play.song.artist << " - " << play.song.title << "\n";
}
```

A play has everything that a match from a callback has, and also a `play_id` and a `start_time`. Leave out the `radio_ids` to get the plays of all your streams, or list several IDs. Without times, you get the last 24 hours. `plays_page()` returns a single page with a `next_cursor`, for example for a web page with a "Next" button.

Times are `std::chrono::system_clock::time_point`. `from_time_t()` makes one from seconds since 1970 (UTC), and with C++20 you can write the date itself: `std::chrono::sys_days{std::chrono::December / 20 / 2026}` is the beginning of that day in UTC. Don't use `std::mktime()` for it, which reads a date as local time.

`streams.report()` counts the plays of each song:

```cpp
audd::StreamReportOptions by_song;
by_song.group_by = {"song"};
for (const auto& row : streams.report(start, end, by_song)) {
    std::cout << row.plays << " " << row.artist << " - " << row.title << "\n";
}
```

Without `group_by`, there's a row for each stream, song and day. The days are in UTC, or in the time zone that you set as `timezone`, for example `Europe/Berlin`. If you set one, let the report begin and end at midnight there, too: otherwise, the first and the last day aren't complete.

`report_file()` gets the report as a CSV or Excel file:

```cpp
const auto file = streams.report_file(start, end, "xlsx");
std::ofstream(file.filename, std::ios::binary) << file.content;
```

A report can cover up to 93 days, and `plays()` any number of days. The first stored plays are from December 19, 2026, and plays are stored only while your account has a callback URL (`https://audd.tech/empty/` is enough). `plays_page()`, `report()` and `report_file()` have `_async` twins. `plays()` has none, because its requests are sent while your loop runs. The [docs](https://docs.audd.io/streams#past-plays-and-airplay-reports) have all the fields.

## Custom catalog (advanced)

> [!WARNING]
> The custom-catalog endpoint is **not** music recognition. It adds songs to your account's **private fingerprint database**, so AudD's recognition can later identify *your own* tracks for *your account only*. If you intended to identify music, use `client.recognize(...)` (or `client.recognize_enterprise(...)` for longer audio files) instead.

```cpp
client.custom_catalog().add(audio_id, audd::SourceFilePath{"/path/to/track.mp3"});

for (const auto& song : client.custom_catalog().list()) {
    std::cout << song.audio_id << " " << song.duration_ms << "\n";
}

client.custom_catalog().del(audio_id);
```

The formats and the limits are in the [documentation](https://docs.audd.io/upload_audio_endpoint).

`add()` is sent once and never retried automatically: check the error before sending it again (an upload to an `audio_id` that already holds a song replaces it).

Custom-catalog access requires a separate subscription. Contact api@audd.io to get it enabled. With this access, `client.recognize(...)` searches your songs instead of our music database. Subscription failures throw `audd::AudDCustomCatalogAccessError`, which carries a long, friendlier message than the generic `Subscription` category.

## Advanced

`client.advanced()` exposes a generic raw-method escape hatch for AudD endpoints not yet wrapped on this SDK:

```cpp
auto body = client.advanced().raw_request("newMethodName", {{"param", "value"}});
// body is a nlohmann::json
```

## License & support

MIT — see [LICENSE](./LICENSE). Security policy: [SECURITY.md](./SECURITY.md).

Bug reports and PRs welcome. For account / API questions, email api@audd.io.

## Vendored dependencies

This SDK vendors three single-header libraries to keep build setup minimal:

- `vendor/nlohmann/json.hpp` — [nlohmann/json](https://github.com/nlohmann/json), MIT
- `vendor/cpp-httplib/httplib.h` — [yhirose/cpp-httplib](https://github.com/yhirose/cpp-httplib), MIT (used by examples)
- `vendor/doctest/doctest.h` — [doctest/doctest](https://github.com/doctest/doctest), MIT (used by tests)

libcurl is the one external dependency (used outbound).

The public headers `#include <nlohmann/json.hpp>`. `install` ships the bundled copy under `include/audd/third_party`, out of the way of any nlohmann/json in the global include directory, and puts it on the exported target's include path, so `find_package(audd)` needs nothing else and your code compiles against the same nlohmann/json (3.11.3) the library was built with. To provide your own copy of that version instead, configure with `-DAUDD_INSTALL_VENDORED_JSON=OFF`.
