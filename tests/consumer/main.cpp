// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Prints the SDK's version, and that a file that doesn't exist is refused.
// Nothing is sent.

#ifdef _WIN32
#include <windows.h> // its macros must not break our headers
#endif

#include <filesystem>
#include <iostream>
#include <stdexcept>

#include <audd/audd.hpp>

int main() {
    audd::AudD client("your-api-token");
    try {
        client.recognize(std::filesystem::path("no such file.mp3"));
    } catch (const std::invalid_argument&) {
        std::cout << "audd " << audd::version() << "\n";
        return 0;
    }
    return 1;
}
