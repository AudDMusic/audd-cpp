// SPDX-License-Identifier: MIT
// Recognize every audio file in a folder and its subfolders, and rename it to
// "Artist - Title". Each run sends one request per file.
//
//     scan_and_rename <folder>             prints the new names, changes nothing
//     scan_and_rename <folder> --apply     renames the files
//
// Set AUDD_API_TOKEN before running.

#include <cctype>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <audd/audd.hpp>

namespace fs = std::filesystem;

namespace {

bool is_audio(const fs::path& p) {
    auto ext = audd::utf8_path(p.extension());
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".mp3" || ext == ".m4a" || ext == ".flac" || ext == ".ogg" || ext == ".wav";
}

std::string sanitize(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') out.push_back('_');
        else out.push_back(c);
    }
    return out;
}

// The API's texts are UTF-8. On Windows, fs::path("...") would read them in the
// system's code page.
fs::path from_utf8(const std::string& s) {
#if defined(__cpp_lib_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

} // anonymous

int main(int argc, char** argv) {
    const bool apply = argc == 3 && std::string(argv[2]) == "--apply";
    if (argc != 2 && !apply) {
        std::cerr << "usage: " << argv[0] << " <folder> [--apply]\n";
        return 2;
    }

    // The whole list first: a file that has just been renamed could turn up
    // again, and would be sent a second time.
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(argv[1])) {
        if (entry.is_regular_file() && is_audio(entry.path())) files.push_back(entry.path());
    }

    audd::AudD client("");
    for (const auto& file : files) {
        const std::string name = audd::utf8_path(file);
        try {
            const auto song = client.recognize(file);
            if (!song || song->artist.empty() || song->title.empty()) {
                std::cout << "skipped: " << name << " (no match)\n";
                continue;
            }
            const std::string new_name = sanitize(song->artist) + " - " + sanitize(song->title) +
                                         audd::utf8_path(file.extension());
            const fs::path target = file.parent_path() / from_utf8(new_name);
            if (target == file) continue;
            if (fs::exists(target)) { // fs::rename() would replace it
                std::cout << "skipped: " << name << " (" << new_name << " exists already)\n";
                continue;
            }
            if (apply) fs::rename(file, target);
            std::cout << name << " -> " << new_name << "\n";
        } catch (const std::exception& e) {
            std::cerr << "skipped: " << name << " (" << e.what() << ")\n";
        }
    }
    if (!apply) std::cout << "Nothing was renamed. Add --apply to rename the files.\n";
    return 0;
}
