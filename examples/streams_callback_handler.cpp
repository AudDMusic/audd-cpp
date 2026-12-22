// SPDX-License-Identifier: MIT
// Receive AudD stream callbacks via an HTTP server (cpp-httplib).
//
//   ./streams_callback_handler   # listens on :8080/audd-callback

#include <iostream>
#include <string>

#include <httplib.h>

#include <audd/audd.hpp>

namespace {

void on_callback(const std::string& body) {
    try {
        auto event = audd::handle_callback(body);
        if (const auto* match = audd::match_or_null(event)) {
            std::cout << "recognized: " << match->song.artist
                      << " — " << match->song.title
                      << " (radio " << match->radio_id
                      << ", score " << match->song.score << ")" << std::endl;
        } else if (const auto* notification = audd::notification_or_null(event)) {
            std::cout << "notification " << notification->notification_code
                      << ": " << notification->notification_message << std::endl;
        }
    } catch (const audd::AudDError& e) {
        std::cout << "not a callback: " << e.what() << std::endl;
    }
}

} // anonymous

int main() {
    httplib::Server server;

    // 200 OK in every case: a callback that gets another status is queued and
    // sent again.
    server.Post("/audd-callback", [](const httplib::Request&, httplib::Response& res,
                                     const httplib::ContentReader& read_body) {
        std::string body;
        read_body([&](const char* data, size_t length) {
            body.append(data, length);
            return true;
        });
        on_callback(body);
        res.status = 200;
    });

    std::cout << "listening on :8080" << std::endl;
    server.listen("0.0.0.0", 8080);
    return 0;
}
