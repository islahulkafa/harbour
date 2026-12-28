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

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
        add_compile_options(
            "$<$<CONFIG:Release>:-g>"
            "$<$<CONFIG:Release>:-Xclang>"
            "$<$<CONFIG:Release>:-gcodeview>"
        )
        add_link_options(
            "$<$<CONFIG:Release>:LINKER:/DEBUG>"
            "$<$<CONFIG:Release>:LINKER:/OPT:REF>"
            "$<$<CONFIG:Release>:LINKER:/OPT:ICF>"
        )
    elseif(MSVC)
        add_compile_options($<$<CONFIG:Release>:/Zi>)
        add_link_options(
            $<$<CONFIG:Release>:/DEBUG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>
        )
    endif()
endif()

include(cmake/Dependencies.cmake)
include(cmake/Rust.cmake)

add_subdirectory(src)

if(BUILD_TESTING OR ENABLE_FUZZERS OR ENABLE_BENCHMARKS)
    add_subdirectory(tests)
endif()

if(WIN32)
    install(TARGETS harbour_cli RUNTIME DESTINATION .)
    if(TARGET harbour)
        install(TARGETS harbour RUNTIME DESTINATION .)
    endif()
    install(FILES LICENSE DESTINATION .)

    set(CPACK_PACKAGE_NAME "Harbour")
    set(CPACK_PACKAGE_VENDOR "Harbour")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native Windows C++23 BitTorrent client")
    set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
    set(CPACK_PACKAGE_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
    set(CPACK_PACKAGE_VERSION_MINOR ${PROJECT_VERSION_MINOR})
    set(CPACK_PACKAGE_VERSION_PATCH ${PROJECT_VERSION_PATCH})
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_GENERATOR "ZIP")
    set(CPACK_PACKAGE_FILE_NAME "harbour-${PROJECT_VERSION}-win64")
    include(CPack)
endif()
