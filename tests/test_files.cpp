// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Music files have names in every alphabet: each way to name a file must open
// it, on every platform.

#include <doctest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <audd/audd.hpp>
#include "internal/http_client.hpp"
#include "internal/source_fields.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using audd_test::LocalServer;

namespace {

// "Bjo:rk - To:kyo:.mp3" with its real letters, in UTF-8 ("\xC3\xB6" is one
// letter of Latin-1, "\xE6\x9D\xB1\xE4\xBA\xAC" are two Japanese ones).
const std::string kName = "Bj\xC3\xB6rk - \xE6\x9D\xB1\xE4\xBA\xAC.mp3";

fs::path from_utf8(const std::string& name) {
#if defined(__cpp_lib_char8_t)
    return fs::path(std::u8string(name.begin(), name.end()));
#else
    return fs::u8path(name);
#endif
}

// A folder with one file in it, removed again at the end.
struct TempFile {
    fs::path    folder;
    fs::path    path;
    std::string content;

    explicit TempFile(std::string bytes) : content(std::move(bytes)) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        folder = fs::temp_directory_path() / ("audd-files-" + std::to_string(now));
        fs::create_directory(folder);
        path = folder / from_utf8(kName);
        std::ofstream(path, std::ios::binary) << content;
    }
    ~TempFile() {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
};

struct Sent {
    std::string name;
    std::string content;
    bool        length_known = false; // not sent in chunks
};

// What the server got as the file.
Sent sent_as(const audd::Source& source) {
    Sent got;
    LocalServer server;
    server.srv.Post("/", [&got](const httplib::Request& req, httplib::Response& res) {
        const auto file = req.get_file_value("file");
        got = {file.filename, file.content, req.has_header("Content-Length")};
        res.set_content("{}", "application/json");
    });
    server.start();
    REQUIRE(server.port != 0);
    audd::internal::HttpClient http("", std::chrono::milliseconds(5000));
    http.post_form(server.base() + "/", audd::internal::prepare_source(source)());
    return got;
}

} // namespace

TEST_CASE("a file is found by its name in UTF-8") {
    const TempFile file(std::string("ID3\0\x1A\r\n", 7) + std::string(300000, 'x'));
    const std::string name = audd::utf8_path(file.path);
    CHECK(name.substr(name.size() - kName.size()) == kName);

    for (const audd::Source& source : {audd::Source{name}, audd::Source{audd::SourceFilePath{name}}}) {
        const Sent sent = sent_as(source);
        CHECK(sent.name == kName);
        CHECK(sent.content.size() == file.content.size());
        CHECK(sent.content == file.content);
        CHECK(sent.length_known);
    }
}

TEST_CASE("the same file can be sent again") {
    const TempFile file("abc");
    const auto fields = audd::internal::prepare_source(audd::utf8_path(file.path));
    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK(fields().file.has_value());
    }
    CHECK(sent_as(audd::utf8_path(file.path)).content == "abc");
    CHECK(sent_as(audd::utf8_path(file.path)).content == "abc");
}

TEST_CASE("a std::filesystem::path can be passed as it is") {
    using Client = audd::AudD;
    using Song = std::optional<audd::RecognitionResult>;
    static_assert(std::is_same_v<decltype(std::declval<Client&>().recognize(std::declval<const fs::path&>())), Song>);
    static_assert(std::is_same_v<decltype(std::declval<Client&>().recognize_async(std::declval<const fs::path&>())), std::future<Song>>);
    static_assert(std::is_same_v<decltype(std::declval<Client&>().recognize_enterprise(std::declval<const fs::path&>())), std::vector<audd::EnterpriseMatch>>);
    static_assert(std::is_same_v<decltype(std::declval<Client&>().recognize_enterprise_async(std::declval<const fs::path&>())), std::future<std::vector<audd::EnterpriseMatch>>>);
    static_assert(std::is_same_v<decltype(std::declval<audd::CustomCatalogClient&>().add(1, std::declval<const fs::path&>())), void>);
    static_assert(std::is_same_v<decltype(std::declval<audd::CustomCatalogClient&>().add_async(1, std::declval<const fs::path&>())), std::future<void>>);
    // The other ways to call it still mean what they did: a string literal is a URL or a name.
    static_assert(std::is_same_v<decltype(std::declval<Client&>().recognize("https://audd.tech/example.mp3")), Song>);

    // A file that isn't there is refused before anything is sent.
    Client client("a-made-up-token");
    CHECK_THROWS_AS(client.recognize(fs::path("no such file.mp3")), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize_enterprise(from_utf8("no " + kName)), std::invalid_argument);
    CHECK_THROWS_AS(client.custom_catalog().add(1, fs::path("no such file.mp3")), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize("no such file.mp3"), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize(audd::SourceFilePath{"no such file.mp3"}), std::invalid_argument);
}

TEST_CASE("a folder is refused before anything is sent") {
    const TempFile file("abc");
    audd::AudD client("a-made-up-token");
    CHECK_THROWS_AS(client.recognize(file.folder), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize(audd::utf8_path(file.folder)), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize(audd::SourceFilePath{audd::utf8_path(file.folder)}), std::invalid_argument);
    CHECK_THROWS_AS(client.recognize_enterprise(file.folder), std::invalid_argument);
}

TEST_CASE("a name that isn't UTF-8 is used as it is") {
    // On Linux, a name is just bytes. (On Windows, this is a name in the system's code page.)
#if defined(__linux__)
    const std::string name = (fs::temp_directory_path() / "audd-latin1-\xF6.mp3").string();
    { std::ofstream(name, std::ios::binary) << "abc"; }
    CHECK(audd::utf8_path(fs::path(name)) == name);
    CHECK(sent_as(name).content == "abc");
    std::error_code ignored;
    fs::remove(name, ignored);
#elif defined(_WIN32)
    if (GetACP() != 1252) return; // the code page of Western Europe and the Americas
    const fs::path path = fs::temp_directory_path() / L"audd-latin1-\u00F6.mp3";
    { std::ofstream(path, std::ios::binary) << "abc"; }
    CHECK(sent_as(fs::temp_directory_path().string() + "audd-latin1-\xF6.mp3").content == "abc");
    std::error_code ignored;
    fs::remove(path, ignored);
#endif
}
