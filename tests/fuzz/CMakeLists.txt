set(HARBOUR_FUZZ_TARGETS
    fuzz_bencode
    fuzz_torrent_meta
    fuzz_magnet
    fuzz_peer_codec
    fuzz_utp_codec
    fuzz_krpc
    fuzz_resume
    fuzz_rss
    fuzz_torznab
    fuzz_inflate
    fuzz_extensions
    fuzz_http_response
    fuzz_tracker
    fuzz_proxy_codecs
    fuzz_lsd_natpmp
    fuzz_update_checker
    fuzz_peer_client_id
    fuzz_ipc_codec
)

foreach(_target ${HARBOUR_FUZZ_TARGETS})
    add_executable(${_target} ${_target}.cpp)
    target_include_directories(${_target} PRIVATE "${CMAKE_SOURCE_DIR}/src")
    if(_target STREQUAL "fuzz_proxy_codecs" OR _target STREQUAL "fuzz_lsd_natpmp")
        target_include_directories(${_target} PRIVATE "${CMAKE_SOURCE_DIR}/rust/include")
    endif()
    target_link_libraries(${_target}
        PRIVATE
            harbour_core
            harbour_warnings
    )
    if(_target STREQUAL "fuzz_update_checker" OR _target STREQUAL "fuzz_ipc_codec")
        target_link_libraries(${_target} PRIVATE harbour_ui_layout)
    endif()
    target_compile_options(${_target} PRIVATE -fsanitize=fuzzer,address -fno-omit-frame-pointer -g)
    target_link_options(${_target} PRIVATE -fsanitize=fuzzer,address)
    if(WIN32 AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        # Match the STL configuration of the prebuilt libFuzzer runtime and unsanitized core.
        target_compile_definitions(${_target} PRIVATE
            _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION _DISABLE_OPTIONAL_ANNOTATION)
    endif()
endforeach()
