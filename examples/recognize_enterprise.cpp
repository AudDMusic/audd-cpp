// SPDX-License-Identifier: MIT
// Recognize the songs in a long file via the enterprise endpoint, with where
// each one plays in the file.
//
//   ./recognize_enterprise https://example.com/long.mp3

#include <iostream>

#include <audd/audd.hpp>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: " << argv[0] << " <url-or-path>\n";
        return 2;
    }

    audd::AudD client("your-api-token"); // Get your API token at dashboard.audd.io
    try {
        audd::EnterpriseOptions opts;
        opts.limit = 1; // recognize at most one 12-second chunk while you try it out
        auto matches = client.recognize_enterprise(std::string{argv[1]}, opts);
        int i = 1;
        for (const auto& m : matches) {
            std::cout << i++ << ". " << m.artist << " — " << m.title
                      << " (at " << m.start_seconds.value_or(0) << " s)\n";
        }
    } catch (const audd::AudDError& e) {
        std::cerr << "audd: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
