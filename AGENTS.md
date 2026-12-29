# AGENTS.md

This repository is the official C++ SDK for the AudD music recognition API: a C++17 library (CMake target `audd::audd`, C++20 optional) linked against libcurl. It wraps the HTTP API (`https://api.audd.io/`, `https://enterprise.audd.io/`): recognition, enterprise recognition of long files, streams and longpoll, custom catalog uploads. Projects consume it with CMake `FetchContent` at a release tag, or install it and use `find_package(audd CONFIG REQUIRED)`.

## Layout

- `include/audd/audd.hpp`: the umbrella header
- `include/audd/client.hpp`: `audd::AudD` and `AudDEvent`; `recognition.hpp`: result types and options (`EnterpriseOptions`, ...); `error.hpp`: `AudDError` and `ErrorCategory`
- `include/audd/source.hpp`, `streams.hpp`, `plays.hpp` (stored plays and airplay reports), `longpoll.hpp`, `callback.hpp`, `custom_catalog.hpp`, `advanced.hpp`, `version.hpp` (`AUDD_CPP_VERSION`)
- `src/*.cpp`: the implementation; `src/internal/`: HTTP client, JSON parsing (`json_parse.hpp`), retry policy, longpoll internals
- `vendor/`: nlohmann/json, plus doctest and cpp-httplib for the tests
- `tests/`: doctest suite; HTTP tests run against a local cpp-httplib server, data in `tests/fixtures/`; `tests/consumer/` is a project that uses the SDK as the README describes it
- `examples/`: example programs
- `CMakeLists.txt`: options `AUDD_CXX20`, `AUDD_BUILD_TESTS`, `AUDD_BUILD_EXAMPLES` (OFF by default), `AUDD_BUILD_SHARED`, `AUDD_BUILD_STATIC`, `AUDD_INSTALL`

## Commands

What CI runs (`.github/workflows/ci.yml`, Ubuntu, macOS and Windows). Dependencies: `sudo apt-get update && sudo apt-get install -y libcurl4-openssl-dev` on Ubuntu, nothing on macOS (it has libcurl), `vcpkg install curl` on Windows (and vcpkg's toolchain file for CMake). Then:

```sh
mkdir -p build
cd build
cmake .. -DAUDD_BUILD_TESTS=ON -DAUDD_BUILD_EXAMPLES=ON
cd ..
cmake --build build -j
ctest --test-dir build --output-on-failure
```

A second job builds and tests as C++20 (Ubuntu), configuring with:

```sh
cmake .. -DAUDD_CXX20=ON -DAUDD_BUILD_TESTS=ON -DAUDD_BUILD_EXAMPLES=ON
```

## Tests and the live API

- Tests must not call the live API. Parse fixtures directly or serve them from a local cpp-httplib server, as `tests/test_http_client.cpp` does. The example programs do call the live API when you run them.
- Never put a real API token in code, tests, fixtures or docs. Use `your-api-token`.

## Conventions a change must keep

- Code must compile as C++17 and as C++20, with GCC, Clang and Microsoft's compiler.
- Public headers are plain ASCII: Microsoft's compiler reads them in the system's code page. They must also work after `windows.h`, whose `min` and `max` are macros.
- Names of files are UTF-8 on Windows: open them with `internal::open_file()`, and turn a `std::filesystem::path` into text with `audd::utf8_path()`.
- Parsing never throws on a missing or wrong-typed field: a convertible scalar is coerced, anything else leaves the field empty and the rest of the result survives. Exceptions come only from `status: error` responses, undecodable JSON, transport failures and invalid caller input. `tests/test_lenient_result.cpp` and `tests/test_coercion.cpp` cover this; extend them when you add a field.
- `recognize()` returns an empty `std::optional` when the request succeeded and no song matched. That is not an error.
- Every blocking method has an `_async` twin returning `std::future` (`recognize_async`, `recognize_enterprise_async`, `streams().add_async`, ...); add both for a new method.
- Type names use `AudD` casing (`audd::AudD`, `AudDError`, `AudDEvent`), never `Audd`.
- Results keep `extras` (`std::map<std::string, nlohmann::json>`) and `raw_response` for fields outside the typed surface; options structs take `extra_parameters`.
- Retries cover connection-level failures (DNS, TCP, TLS) with backoff; post-upload errors aren't retried, and custom catalog `add()` is never retried automatically.
- Source files start with `// SPDX-License-Identifier: MIT` and `// Copyright (c) 2026 AudD, LLC (https://audd.io)`.
- README.md is the full reference. Update it when the public API changes.
- The version is `VERSION` in `CMakeLists.txt` and `AUDD_CPP_VERSION` in `include/audd/version.hpp`; consumers pin release tags such as `v1.5.18`. Don't tag unless asked.

## Using this SDK in another project

From the README (CMake):

```cmake
include(FetchContent)
FetchContent_Declare(audd
    GIT_REPOSITORY https://github.com/AudDMusic/audd-cpp.git
    GIT_TAG        v1.5.18
)
FetchContent_MakeAvailable(audd)
target_link_libraries(your_app PRIVATE audd::audd)
```

```cpp
#include <iostream>
#include <audd/audd.hpp>

int main() {
    audd::AudD client("your-api-token"); // get a real token at dashboard.audd.io

    try {
        auto result = client.recognize("https://audd.tech/example.mp3");
        if (!result) {
            std::cout << "no match\n";
            return 0;
        }
        std::cout << result->artist << " - " << result->title << "\n";
    } catch (const audd::AudDError& e) {
        std::cerr << e.what() << "\n"; // e.g. "[#900] ..." for an invalid token
        return 1;
    }
}
```

- An empty token (`audd::AudD client("");`) makes the SDK read `AUDD_API_TOKEN`. Get a token at https://dashboard.audd.io.
- For long files (full songs, videos, broadcasts, DJ sets) use the enterprise endpoint. It counts one request per 12 seconds of audio, so always set `limit` while developing:

  ```cpp
  audd::EnterpriseOptions opts;
  opts.limit = 1;
  auto matches = client.recognize_enterprise("/path/to/broadcast.mp3", opts);
  ```

- Full docs: https://docs.audd.io/sdks/cpp (markdown: https://docs.audd.io/sdks/cpp.md). Guide for agents adding AudD to a project: https://docs.audd.io/AGENTS.md
