cmake_minimum_required(VERSION 3.25)
project(harbour VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
include(cmake/CompilerWarnings.cmake)
include(cmake/Sanitizers.cmake)

option(ENABLE_FUZZERS "Build libFuzzer targets under tests/fuzz" OFF)
option(ENABLE_BENCHMARKS "Build Google Benchmark targets under tests/bench" OFF)

if(WIN32)
    if(ENABLE_FUZZERS)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
    elseif(ENABLE_ASAN OR ENABLE_UBSAN)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    else()
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
endif()

include(cmake/Dependencies.cmake)

add_subdirectory(src)

if(BUILD_TESTING OR ENABLE_FUZZERS OR ENABLE_BENCHMARKS)
    add_subdirectory(tests)
endif()
