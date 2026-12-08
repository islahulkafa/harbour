add_library(harbour_platform STATIC
    platform/endpoint.cpp
    platform/socket_win32.cpp
    platform/poller_win32.cpp
    platform/file_win32.cpp
    platform/thread_pool.cpp
    platform/tls_schannel.cpp
)

target_compile_features(harbour_platform PUBLIC cxx_std_23)
target_include_directories(harbour_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(harbour_platform
    PRIVATE
        harbour_warnings
        harbour_sanitizers
        $<$<BOOL:${WIN32}>:ws2_32>
        $<$<BOOL:${WIN32}>:secur32>
)

add_library(harbour_core STATIC
    core/version.cpp
    crypto/sha1.cpp
    crypto/sha256.cpp
    crypto/merkle_tree.cpp
    crypto/rc4.cpp
    crypto/bigint.cpp
    crypto/random.cpp
    bencode/bencode.cpp
    torrent/torrent_meta.cpp
    torrent/torrent_creator.cpp
    torrent/magnet_uri.cpp
    torrent/resume_data.cpp
    storage/piece_mapper.cpp
    storage/block_cache.cpp
    storage/disk_manager.cpp
    tracker/url.cpp
    tracker/http_client.cpp
    tracker/http_tracker.cpp
    tracker/udp_tracker.cpp
    tracker/tracker_manager.cpp
    dht/routing_table.cpp
    dht/krpc_codec.cpp
    dht/dht_node.cpp
    net/ip_filter.cpp
    net/socks5.cpp
    net/utp_codec.cpp
    net/utp_manager.cpp
    net/web_seed_manager.cpp
    peer/tcp_transport.cpp
    peer/socks5_transport.cpp
    peer/utp_transport.cpp
    peer/peer_codec.cpp
    peer/peer_connection.cpp
    peer/extension_protocol.cpp
    peer/mse_handshake.cpp
    swarm/piece_picker.cpp
    swarm/choker.cpp
    swarm/rate_limiter.cpp
    session/settings.cpp
    session/automation.cpp
    session/lsd_service.cpp
    session/port_mapper.cpp
    session/torrent_session.cpp
    session/session.cpp
)

target_compile_features(harbour_core PUBLIC cxx_std_23)
target_include_directories(harbour_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(harbour_core
    PUBLIC
        harbour_platform
    PRIVATE
        harbour_warnings
        harbour_sanitizers
        $<$<BOOL:${WIN32}>:bcrypt>
        $<$<BOOL:${WIN32}>:iphlpapi>
)

add_executable(harbour_cli
    cli/main.cpp
)
target_link_libraries(harbour_cli
    PRIVATE
        harbour_core
        harbour_warnings
        harbour_sanitizers
)

add_library(harbour_ui_layout STATIC
    ui/theme.cpp
    ui/ui_state.cpp
    ui/yoga_node.cpp
    ui/widget_state.cpp
)
target_compile_features(harbour_ui_layout PUBLIC cxx_std_23)
target_include_directories(harbour_ui_layout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(harbour_ui_layout
    PUBLIC
        yogacore
    PRIVATE
        harbour_core
        harbour_warnings
        harbour_sanitizers
)

if(WIN32 AND HARBOUR_HAS_SKIA)
    add_executable(harbour WIN32
        ui/win32_window.cpp
        ui/d3d12_skia_backend.cpp
        ui/icons.cpp
        ui/widgets.cpp
        ui/piece_heatmap.cpp
        ui/speed_chart.cpp
        ui/add_torrent_dialog.cpp
        ui/create_torrent_dialog.cpp
        ui/label_dialog.cpp
        ui/remove_torrent_dialog.cpp
        ui/settings_dialog.cpp
        ui/torrent_options_dialog.cpp
        ui/windows_integration.cpp
        ui/app.cpp
        ui/main.cpp
    )
    target_compile_features(harbour PRIVATE cxx_std_23)
    target_include_directories(harbour PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(harbour
        PRIVATE
            harbour_core
            harbour_ui_layout
            harbour_skia
            advapi32
            dwmapi
            dxguid
            shell32
            uuid
            harbour_warnings
            harbour_sanitizers
    )
endif()
