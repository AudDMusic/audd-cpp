# A project that uses the SDK, as the README describes it:
#   -DFETCHCONTENT_SOURCE_DIR_AUDD=<this repository>    with FetchContent
#   -DCMAKE_PREFIX_PATH=<where it's installed> -DINSTALLED=ON    with find_package
cmake_minimum_required(VERSION 3.16)
project(consumer LANGUAGES CXX)

add_executable(consumer main.cpp)

if(INSTALLED)
    find_package(audd CONFIG REQUIRED)
else()
    include(FetchContent)
    FetchContent_Declare(audd
        GIT_REPOSITORY https://github.com/AudDMusic/audd-cpp.git
        GIT_TAG        main
    )
    FetchContent_MakeAvailable(audd)
endif()
target_link_libraries(consumer PRIVATE audd::audd)
