find_program(HARBOUR_CARGO_EXECUTABLE cargo REQUIRED)

set(HARBOUR_RUST_WORKSPACE "${CMAKE_CURRENT_SOURCE_DIR}/rust")
set(HARBOUR_RUST_MANIFEST "${HARBOUR_RUST_WORKSPACE}/Cargo.toml")
set(HARBOUR_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/cargo-target")

if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    set(HARBOUR_RUST_PROFILE "release")
    set(HARBOUR_RUST_PROFILE_FLAG "--release")
else()
    set(HARBOUR_RUST_PROFILE "debug")
    set(HARBOUR_RUST_PROFILE_FLAG "")
endif()

if(WIN32)
    set(HARBOUR_RS_LIB "${HARBOUR_RUST_TARGET_DIR}/${HARBOUR_RUST_PROFILE}/harbour_rs.lib")
else()
    set(HARBOUR_RS_LIB "${HARBOUR_RUST_TARGET_DIR}/${HARBOUR_RUST_PROFILE}/libharbour_rs.a")
endif()

file(GLOB_RECURSE HARBOUR_RUST_SOURCES CONFIGURE_DEPENDS
    "${HARBOUR_RUST_WORKSPACE}/Cargo.toml"
    "${HARBOUR_RUST_WORKSPACE}/Cargo.lock"
    "${HARBOUR_RUST_WORKSPACE}/crates/*.toml"
    "${HARBOUR_RUST_WORKSPACE}/crates/*/src/*.rs"
    "${HARBOUR_RUST_WORKSPACE}/crates/*/src/**/*.rs"
    "${HARBOUR_RUST_WORKSPACE}/include/*.h"
)

add_custom_command(
    OUTPUT "${HARBOUR_RS_LIB}"
    COMMAND "${HARBOUR_CARGO_EXECUTABLE}" build
        --manifest-path "${HARBOUR_RUST_MANIFEST}"
        --package harbour_ffi
        --lib
        --target-dir "${HARBOUR_RUST_TARGET_DIR}"
        ${HARBOUR_RUST_PROFILE_FLAG}
    DEPENDS ${HARBOUR_RUST_SOURCES}
    WORKING_DIRECTORY "${HARBOUR_RUST_WORKSPACE}"
    COMMENT "Building harbour_rs (${HARBOUR_RUST_PROFILE})"
    VERBATIM
)

add_custom_target(harbour_rs_build DEPENDS "${HARBOUR_RS_LIB}")

add_library(harbour_rs STATIC IMPORTED GLOBAL)
add_dependencies(harbour_rs harbour_rs_build)
set_target_properties(harbour_rs PROPERTIES
    IMPORTED_LOCATION "${HARBOUR_RS_LIB}"
)
target_include_directories(harbour_rs INTERFACE
    "${HARBOUR_RUST_WORKSPACE}/include"
)

if(WIN32)
    target_link_libraries(harbour_rs INTERFACE
        ws2_32
        bcrypt
        userenv
        ntdll
        advapi32
        kernel32
        synchronization
    )
endif()
