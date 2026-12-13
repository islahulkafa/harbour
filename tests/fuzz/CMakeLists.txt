set(HARBOUR_FUZZ_TARGETS
    fuzz_bencode
    fuzz_torrent_meta
    fuzz_magnet
    fuzz_peer_codec
    fuzz_utp_codec
    fuzz_krpc
    fuzz_resume
    fuzz_rss
    fuzz_json
    fuzz_http_request
    fuzz_inflate
)

foreach(_target ${HARBOUR_FUZZ_TARGETS})
    add_executable(${_target} ${_target}.cpp)
    target_include_directories(${_target} PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(${_target}
        PRIVATE
            harbour_core
            harbour_warnings
    )
    target_compile_options(${_target} PRIVATE -fsanitize=fuzzer,address -fno-omit-frame-pointer -g)
    target_link_options(${_target} PRIVATE -fsanitize=fuzzer,address)
endforeach()
