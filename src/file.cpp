// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include "internal/file.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace audd::internal {

std::FILE* open_file(const std::string& path) noexcept {
#ifdef _WIN32
    // The narrow fopen() would read the name in the system's code page, which
    // has only some of the letters that names of music files are made of.
    try {
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0);
        if (length > 0) {
            std::wstring wide(static_cast<std::size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, wide.data(), length);
            if (std::FILE* file = _wfopen(wide.c_str(), L"rb")) return file;
        }
    } catch (...) { // no memory for the name
        return nullptr;
    }
    return std::fopen(path.c_str(), "rb");
#else
    std::FILE* file = std::fopen(path.c_str(), "rb");
    struct stat info {};
    if (file != nullptr && fstat(fileno(file), &info) == 0 && S_ISDIR(info.st_mode)) {
        std::fclose(file); // a folder can be opened here, but not read
        return nullptr;
    }
    return file;
#endif
}

} // namespace audd::internal
