if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga/yoga/CMakeLists.txt")
    message(FATAL_ERROR "Missing third_party/yoga submodule. Run: git submodule update --init --recursive")
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/skia/BUILD.gn")
    message(FATAL_ERROR "Missing third_party/skia submodule. Run: git submodule update --init --recursive")
endif()

set(BUILD_TESTING_SAVED ${BUILD_TESTING})
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/yoga/yoga EXCLUDE_FROM_ALL SYSTEM)
set(BUILD_TESTING ${BUILD_TESTING_SAVED} CACHE BOOL "" FORCE)

if(BUILD_TESTING)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
        message(FATAL_ERROR "Missing third_party/googletest submodule. Run: git submodule update --init --recursive")
    endif()
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL SYSTEM)
endif()

if(ENABLE_BENCHMARKS)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/benchmark/CMakeLists.txt")
        message(FATAL_ERROR "Missing third_party/benchmark submodule. Run: git submodule update --init --recursive")
    endif()
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_DOWNLOAD_DEPENDENCIES OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/benchmark EXCLUDE_FROM_ALL SYSTEM)
endif()

set(HARBOUR_SKIA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/skia")
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    set(HARBOUR_SKIA_OUT "${HARBOUR_SKIA_ROOT}/out/Release")
else()
    set(HARBOUR_SKIA_OUT "${HARBOUR_SKIA_ROOT}/out/Debug")
endif()

set(HARBOUR_SKIA_LIB "${HARBOUR_SKIA_OUT}/skia.lib")
if(WIN32 AND EXISTS "${HARBOUR_SKIA_LIB}")
    set(HARBOUR_HAS_SKIA TRUE)
    add_library(harbour_skia STATIC IMPORTED GLOBAL)
    set_target_properties(harbour_skia PROPERTIES
        IMPORTED_LOCATION "${HARBOUR_SKIA_LIB}"
    )
    target_include_directories(harbour_skia SYSTEM INTERFACE
        "${HARBOUR_SKIA_ROOT}"
        "${HARBOUR_SKIA_ROOT}/include"
    )
    target_compile_definitions(harbour_skia INTERFACE
        SK_GANESH
        SK_DIRECT3D
        $<$<CONFIG:Debug>:SK_DEBUG>
        $<$<NOT:$<CONFIG:Debug>>:SK_RELEASE>
    )
    target_link_libraries(harbour_skia INTERFACE
        d3d12
        dxgi
        d3dcompiler
        dwrite
        usp10
        gdi32
        user32
        ole32
        oleaut32
        winmm
    )
    foreach(_skia_dep raw_ptr allocator_base allocator_core)
        if(EXISTS "${HARBOUR_SKIA_OUT}/${_skia_dep}.lib")
            target_link_libraries(harbour_skia INTERFACE "${HARBOUR_SKIA_OUT}/${_skia_dep}.lib")
        endif()
    endforeach()
    message(STATUS "Found Skia library at ${HARBOUR_SKIA_LIB}")
else()
    set(HARBOUR_HAS_SKIA FALSE)
    message(STATUS "Skia library not built yet (${HARBOUR_SKIA_LIB}); GUI target deferred until scripts/bootstrap-skia.ps1 runs.")
endif()
