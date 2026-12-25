// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#ifndef AUDD_SOURCE_HPP
#define AUDD_SOURCE_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace audd {

// SourceUrl is a typed wrapper around an HTTP(S) URL. Construct explicitly
// when you want to disambiguate from file paths (rare: the std::string
// auto-detect handles HTTP(S) prefixes).
struct SourceUrl { std::string url; };

// SourceFilePath is a typed wrapper around a local-file path. On Windows,
// `path` is UTF-8 (text in the system's code page works as well).
struct SourceFilePath { std::string path; };

// SourceBytes wraps raw audio bytes (e.g. from a memory buffer).
// `mime_type` defaults to "application/octet-stream" if left empty.
struct SourceBytes {
    std::vector<std::uint8_t> bytes;
    std::string               name      = "upload.bin";
    std::string               mime_type = "application/octet-stream";
};

// Source is the typed sum of accepted recognition inputs:
//   - std::string is auto-classified: HTTP(S) URL when it starts with
//     "http://" / "https://"; otherwise an existing file path.
//   - SourceUrl / SourceFilePath force the classification.
//   - SourceBytes is raw bytes.
using Source = std::variant<std::string, SourceUrl, SourceFilePath, SourceBytes>;

// utf8_path returns a std::filesystem::path as the text for a Source. Use it
// instead of path.string(), which on Windows only keeps the letters of the
// system's code page, and throws for others.
inline std::string utf8_path(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto text = path.u8string(); // a std::u8string since C++20
    return std::string(text.begin(), text.end());
#else
    return path.string();
#endif
}

// if_path enables an overload for std::filesystem::path only. A plain overload
// would make a call with a string literal ambiguous.
template <typename Path>
using if_path = std::enable_if_t<std::is_same_v<Path, std::filesystem::path>, int>;

} // namespace audd

#endif // AUDD_SOURCE_HPP
