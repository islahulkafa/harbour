if(BUILD_TESTING)
    include(GoogleTest)

    set(UNIT_TEST_SOURCES
    unit/test_smoke.cpp
    unit/test_crypto.cpp
    unit/test_bencode.cpp
    unit/test_torrent_meta.cpp
    unit/test_platform.cpp
    unit/test_storage.cpp
    unit/test_tracker.cpp
    unit/test_peer_wire.cpp
    unit/test_swarm.cpp
    unit/test_extensions.cpp
    unit/test_dht.cpp
    unit/test_mse_nat.cpp
    unit/test_ip_filter.cpp
    unit/test_socks5.cpp
    unit/test_utp.cpp
    unit/test_torrent_creator.cpp
    unit/test_web_seed.cpp
    unit/test_automation.cpp
    unit/test_merkle_v2.cpp
    unit/test_power_features.cpp
    unit/test_ui_layout.cpp
    unit/test_web_api.cpp
    unit/test_hardening.cpp
)

add_executable(unit_tests ${UNIT_TEST_SOURCES})
target_link_libraries(unit_tests
    PRIVATE
        harbour_core
        harbour_ui_layout
        yogacore
        harbour_warnings
        harbour_sanitizers
        GTest::gtest
        GTest::gmock
        GTest::gtest_main
)
target_include_directories(unit_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")

gtest_discover_tests(unit_tests
    PROPERTIES
        LABELS "unit"
        DISCOVERY_TIMEOUT 15
)

set(INTEGRATION_TEST_SOURCES
    integration/test_loopback_swarm.cpp
    integration/test_magnet_transfer.cpp
    integration/test_dht_lookup.cpp
    integration/test_fast_resume.cpp
    integration/test_networking_privacy.cpp
    integration/test_organization_queueing.cpp
    integration/test_protocol_controls.cpp
    integration/test_automation_workflows.cpp
    integration/test_bittorrent_v2.cpp
    integration/test_power_features_integration.cpp
    integration/test_remote_api.cpp
    integration/test_hardening_integration.cpp
)

add_executable(integration_tests ${INTEGRATION_TEST_SOURCES})
target_link_libraries(integration_tests
    PRIVATE
        harbour_core
        harbour_warnings
        harbour_sanitizers
        GTest::gtest
        GTest::gmock
        GTest::gtest_main
)
target_include_directories(integration_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")

    gtest_discover_tests(integration_tests
        PROPERTIES
            LABELS "integration"
            DISCOVERY_TIMEOUT 30
    )
endif()

if(ENABLE_FUZZERS)
    add_subdirectory(fuzz)
endif()

if(ENABLE_BENCHMARKS)
    add_subdirectory(bench)
endif()
