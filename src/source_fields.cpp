// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)

#include "internal/source_fields.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include "internal/file.hpp"

namespace audd::internal {

namespace {

SourceReopener url_fields(std::string url) {
    return [url = std::move(url)] {
        FormFields f;
        f.data["url"] = url;
        return f;
    };
}

bool can_be_opened(const std::string& path) {
    std::FILE* file = open_file(path);
    if (file != nullptr) std::fclose(file);
    return file != nullptr;
}

SourceReopener path_fields(std::string path) {
    return [path = std::move(path)] {
        FileField file;
        file.name = path.substr(path.find_last_of("/\\") + 1);
        if (file.name.empty()) file.name = "upload.bin";
        file.content_type = "application/octet-stream";
        file.path = path;
        FormFields f;
        f.file = std::move(file);
        return f;
    };
}

} // anonymous

SourceReopener prepare_source(const Source& source) {
    return std::visit([](const auto& v) -> SourceReopener {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::string>) {
            if (v.rfind("http://", 0) == 0 || v.rfind("https://", 0) == 0) return url_fields(v);
            if (can_be_opened(v)) return path_fields(v);
            throw std::invalid_argument(
                "audd: \"" + v +
                "\" is not an HTTP URL (must start with http:// or https://) "
                "and is not an existing file path; pass a URL string, a file "
                "path string, an audd::SourceBytes, or an explicit "
                "audd::SourceUrl / audd::SourceFilePath");
        } else if constexpr (std::is_same_v<T, SourceUrl>) {
            return url_fields(v.url);
        } else if constexpr (std::is_same_v<T, SourceFilePath>) {
            if (!can_be_opened(v.path)) {
                throw std::invalid_argument("audd: the file \"" + v.path + "\" can't be opened");
            }
            return path_fields(v.path);
        } else {
            return [copy = v] {
                FileField file;
                file.name = copy.name;
                file.content_type = copy.mime_type;
                file.bytes = copy.bytes;
                FormFields f;
                f.file = std::move(file);
                return f;
            };
        }
    }, source);
}

} // namespace audd::internal
