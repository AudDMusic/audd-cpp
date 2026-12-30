// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_PLAYS_HPP
#define AUDD_PLAYS_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <audd/callback.hpp>

namespace audd {

class AudD; // forward

// StreamPlay is one stored play of a song on a stream: everything that the
// callback for it had, plus its ID and start time. play_length is 0 for streams
// with callbacks "before". raw_response is the play as JSON.
struct StreamPlay : StreamCallbackMatch {
    std::string  play_id;        // the same in every request, so you can use it as a key
    std::int64_t start_time = 0; // seconds since 1970 (UTC)
};

// StreamPlaysPage is one page of stored plays.
struct StreamPlaysPage {
    std::vector<StreamPlay> plays;
    std::string             next_cursor; // the `cursor` for the next page; empty on the last one

    std::map<std::string, nlohmann::json> extras;
    std::string                           raw_response;
};

// StreamReportRow is one row of an airplay report: how often a song was
// played. radio_id and date are set if the report is grouped by stream and by
// day.
struct StreamReportRow {
    std::int64_t       radio_id = 0;
    std::string        date; // YYYY-MM-DD, in the time zone of the report
    std::string        artist;
    std::string        title;
    std::string        album;
    std::string        label;
    std::string        isrc;
    std::string        upc;
    std::optional<std::int64_t> audio_id; // a song from your custom catalog
    int                plays = 0;
    // play_length is for how long the song was played in all of these plays
    // together, in seconds. Plays without a length count as 0, for example all
    // plays of streams with callbacks "before".
    std::int64_t       play_length = 0;

    std::map<std::string, nlohmann::json> extras;
    std::string                           raw_response;
};

// StreamReportFile is an airplay report as a CSV or Excel file.
struct StreamReportFile {
    std::string filename; // for example "audd-airplay-20261201-20261231.csv"
    std::string content;  // the bytes of the file
};

// StreamPlaysOptions says which plays StreamsClient::plays goes through.
struct StreamPlaysOptions {
    // radio_ids are the streams, for example {7} or {7, 8}. Leave it out for
    // all of your streams, also the ones you've deleted.
    std::optional<std::vector<std::int64_t>> radio_ids;
    // from_time and to_time are the time range: plays that started at from_time
    // or later, and before to_time. Without to_time, it ends now. Without
    // from_time, it starts 24 hours before to_time.
    //
    // For a time in seconds since 1970 (UTC), use system_clock::from_time_t().
    // Don't make one with std::mktime(), which reads a date as local time.
    std::optional<std::chrono::system_clock::time_point> from_time;
    std::optional<std::chrono::system_clock::time_point> to_time;
    // order is "asc" for the oldest plays first, or "desc" for the newest.
    std::string order = "asc";
    // page_size is how many plays each request asks for, up to 1000. A larger
    // number is faster, but if your callbacks have data from Apple Music or
    // Spotify, 1000 plays can be 12 MB.
    int page_size = 100;
    // extra_parameters carries arbitrary form fields the typed params don't
    // cover. Typed params win on collision.
    std::map<std::string, std::string> extra_parameters;
};

// StreamPlaysPageOptions says which plays StreamsClient::plays_page returns.
struct StreamPlaysPageOptions {
    // radio_ids, from_time and to_time are the same as in StreamPlaysOptions,
    // but the range can be at most 93 days long.
    std::optional<std::vector<std::int64_t>>             radio_ids;
    std::optional<std::chrono::system_clock::time_point> from_time;
    std::optional<std::chrono::system_clock::time_point> to_time;
    // order is "asc" for the oldest plays first (the default), or "desc" for
    // the newest.
    std::string order;
    // limit is how many plays you want on the page, up to 1000 (100 by default).
    std::optional<int> limit;
    // cursor is the next_cursor of the page before this one. With a cursor, you
    // can leave out everything else.
    std::string cursor;
    // extra_parameters carries arbitrary form fields the typed params don't
    // cover. Typed params win on collision.
    std::map<std::string, std::string> extra_parameters;
};

// StreamReportOptions controls StreamsClient::report and report_file.
struct StreamReportOptions {
    // radio_ids are the streams, for example {7} or {7, 8}. Leave it out for
    // all of your streams.
    std::optional<std::vector<std::int64_t>> radio_ids;
    // group_by is {"stream", "song", "day"} (the default), {"stream", "song"},
    // {"song", "day"} or {"song"}.
    std::vector<std::string> group_by;
    // timezone is the time zone for the days, for example "Europe/Berlin". It's
    // "UTC" by default.
    std::string timezone;
    // extra_parameters carries arbitrary form fields the typed params don't
    // cover. Typed params win on collision.
    std::map<std::string, std::string> extra_parameters;
};

// StreamPlays is all the plays of a time range, for a range-based for loop. You
// get it from StreamsClient::plays.
//
// The plays are requested page by page while you read, and a play is gone when
// the loop moves on: copy or move the ones you want to keep. If a request
// fails, begin() or ++ throws what the other methods throw. The iterator is
// still at the last play then, and ++ asks for the same page again.
//
// Each loop starts again with the first play. The AudD client has to outlive
// the loop; the options don't have to.
class StreamPlays {
public:
    // iterator is an input iterator. Its copies move on together.
    class iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type        = StreamPlay;
        using difference_type   = std::ptrdiff_t;
        using pointer           = StreamPlay*;
        using reference         = StreamPlay&;

        iterator() = default; // the end

        reference operator*() const;
        pointer   operator->() const { return &**this; }
        iterator& operator++();
        void      operator++(int) { ++*this; }

        friend bool operator==(const iterator& a, const iterator& b) noexcept { return a.state_ == b.state_; }
        friend bool operator!=(const iterator& a, const iterator& b) noexcept { return a.state_ != b.state_; }

    private:
        friend class StreamPlays;
        struct State;
        std::shared_ptr<State> state_; // empty at the end
    };

    // begin sends the first request.
    iterator begin() const;
    iterator end() const { return {}; }

private:
    friend class StreamsClient;
    StreamPlays(AudD* client, const StreamPlaysOptions& options);

    AudD*              client_;
    StreamPlaysOptions options_;
};

} // namespace audd

#endif // AUDD_PLAYS_HPP
