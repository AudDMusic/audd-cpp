// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Opens files by name. Not part of the public API.

#ifndef AUDD_INTERNAL_FILE_HPP
#define AUDD_INTERNAL_FILE_HPP

#include <cstdio>
#include <string>

namespace audd::internal {

// open_file opens a file for reading, or returns nullptr (for a folder, too).
// On Windows, `path` is UTF-8, or text in the system's code page if it isn't
// valid UTF-8 or if there is no such file.
std::FILE* open_file(const std::string& path) noexcept;

} // namespace audd::internal

#endif // AUDD_INTERNAL_FILE_HPP
