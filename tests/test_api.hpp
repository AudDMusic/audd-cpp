// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// A client and the local server that answers it, for calls that use the
// client's own address of the API.

#ifndef AUDD_TEST_API_HPP
#define AUDD_TEST_API_HPP

#include <doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <audd/audd.hpp>
#include "internal/client_internal.hpp"
#include "test_support.hpp"

namespace audd_test {

struct Answer {
    std::string body;
    std::string content_type        = "application/json"; // "" for none
    std::string content_disposition = "";
    int         status              = 200;
    bool        broken              = false; // the connection ends before the body
};

inline Answer success(const std::string& result) {
    return {R"({"status":"success","result":)" + result + "}"};
}

inline Answer api_error(int code, const std::string& message) {
    return {R"({"status":"error","error":{"error_code":)" + std::to_string(code) + R"(,"error_message":")" +
            message + R"("}})"};
}

inline Answer broken() {
    Answer a;
    a.broken = true;
    return a;
}

// Api is a client and its server, which gives the answers one after another,
// and then the last one again and again.
struct Api {
    std::mutex             mutex;
    std::vector<Answer>    answers;
    std::size_t            count = 0; // of the requests
    std::string            asked_since;
    std::string            tokens_sent;
    std::atomic<int>       delay_ms{0}; // before each answer
    audd::AudD             client;
    LocalServer            server; // the last member: it stops before the others are gone

    explicit Api(std::vector<Answer> a, audd::ClientConfig config = {})
        : answers(std::move(a)), client("t", quick(std::move(config))) {
        server.srv.Post(R"(/\w+/)", [this](const httplib::Request& req, httplib::Response& res) { answer(req, res); });
        // httplib always sends a content type: "none" is taken out here, and "empty" loses its value.
        server.srv.set_post_routing_handler([](const httplib::Request&, httplib::Response& res) {
            const std::string type = res.get_header_value("Content-Type");
            if (type != "none" && type != "empty") return;
            res.headers.erase("Content-Type");
            if (type == "empty") res.headers.emplace("Content-Type", "");
        });
        server.start();
        REQUIRE(server.port != 0);
        client.internal()->api_base = server.base();
    }

    // asked returns the requests since the last call of asked(), one per line:
    // the method and the form fields without the token.
    std::string asked() {
        std::lock_guard<std::mutex> lock(mutex);
        return std::exchange(asked_since, "");
    }
    std::string tokens() {
        std::lock_guard<std::mutex> lock(mutex);
        return tokens_sent;
    }

    static audd::ClientConfig quick(audd::ClientConfig config) {
        config.backoff_factor = std::chrono::milliseconds(1);
        return config;
    }

    void answer(const httplib::Request& req, httplib::Response& res) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms.load()));
        std::lock_guard<std::mutex> lock(mutex);
        const Answer& a = answers[std::min(count++, answers.size() - 1)];
        asked_since += req.path.substr(1, req.path.size() - 2);
        for (const auto& field : req.params) {
            if (field.first == "api_token") tokens_sent += field.second + " ";
            else asked_since += " " + field.first + "=" + field.second;
        }
        asked_since += "\n";
        res.status = a.status;
        if (!a.content_disposition.empty()) res.set_header("Content-Disposition", a.content_disposition);
        if (a.broken) {
            res.set_content_provider(10, "application/json",
                                     [](std::size_t, std::size_t, httplib::DataSink&) { return false; });
        } else {
            res.set_content(a.body, a.content_type.empty() ? "none" : a.content_type);
        }
    }
};

// thrown_by returns the error of the API that `call` throws.
inline audd::AudDApiError thrown_by(const std::function<void()>& call) {
    try {
        call();
    } catch (const audd::AudDApiError& e) {
        return e;
    }
    FAIL("no AudDApiError");
    return audd::AudDApiError(0, "", 0, "");
}

} // namespace audd_test

#endif // AUDD_TEST_API_HPP
