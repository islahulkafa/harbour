add_library(harbour_platform STATIC
    platform/endpoint.cpp
    platform/network_interface_win32.cpp
    platform/socket_win32.cpp
    platform/poller_win32.cpp
    platform/file_win32.cpp
    platform/thread_pool.cpp
    platform/tls_schannel.cpp
    platform/dpapi_win32.cpp
    platform/crash_handler_win32.cpp
)

target_compile_features(harbour_platform PUBLIC cxx_std_23)
target_include_directories(harbour_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(harbour_platform
    PRIVATE
        harbour_warnings
        harbour_sanitizers
        $<$<BOOL:${WIN32}>:ws2_32>
        $<$<BOOL:${WIN32}>:secur32>
        $<$<BOOL:${WIN32}>:iphlpapi>
        $<$<BOOL:${WIN32}>:crypt32>
)

add_library(harbour_core STATIC
    core/version.cpp
    core/inflate.cpp
    session/search_engine.cpp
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
    dht/dht_security.cpp
    dht/krpc_codec.cpp
    dht/dht_node.cpp
    net/ip_filter.cpp
    net/socks5.cpp
    net/http_proxy.cpp
    net/utp_codec.cpp
    net/utp_manager.cpp
    net/web_seed_manager.cpp
    peer/tcp_transport.cpp
    peer/socks5_transport.cpp
    peer/http_proxy_transport.cpp
    peer/utp_transport.cpp
    peer/peer_codec.cpp
    peer/peer_client_id.cpp
    peer/peer_connection.cpp
    peer/peer_priority.cpp
    peer/extension_protocol.cpp
    peer/mse_handshake.cpp
    swarm/piece_picker.cpp
    swarm/super_seeder.cpp
    swarm/choker.cpp
    swarm/rate_limiter.cpp
    session/settings.cpp
    session/session_log.cpp
    session/session_stats.cpp
    session/rss_engine.cpp
    session/automation.cpp
    session/lsd_service.cpp
    session/port_mapper.cpp
    session/torrent_session.cpp
    session/torrent_session_io.cpp
    session/torrent_session_peers.cpp
    session/torrent_session_wire.cpp
    session/session.cpp
    session/session_commands.cpp
    session/session_persistence.cpp
)

target_compile_features(harbour_core PUBLIC cxx_std_23)
target_include_directories(harbour_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(harbour_core
    PUBLIC
        HARBOUR_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        HARBOUR_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        HARBOUR_VERSION_PATCH=${PROJECT_VERSION_PATCH}
        HARBOUR_VERSION_STRING="${PROJECT_VERSION}"
)
target_link_libraries(harbour_core
    PUBLIC
        harbour_platform
    PRIVATE
        harbour_rs
        harbour_warnings
        harbour_sanitizers
        $<$<BOOL:${WIN32}>:bcrypt>
        $<$<BOOL:${WIN32}>:iphlpapi>
)

add_executable(harbour_cli
    cli/main.cpp
    $<$<BOOL:${WIN32}>:cli/harbour_cli.rc>
    $<$<BOOL:${WIN32}>:ui/platform/harbour.manifest>
)
target_link_libraries(harbour_cli
    PRIVATE
        harbour_core
        harbour_warnings
        harbour_sanitizers
)

add_library(harbour_ui_layout STATIC
    ui/layout/theme.cpp
    ui/layout/ui_state.cpp
    ui/layout/yoga_node.cpp
    ui/layout/widget_state.cpp
    ui/layout/file_tree.cpp
    ui/layout/ipc_codec.cpp
    ui/layout/update_checker.cpp
)
target_compile_features(harbour_ui_layout PUBLIC cxx_std_23)
target_include_directories(harbour_ui_layout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(harbour_ui_layout
    PUBLIC
        yogacore
    PRIVATE
        harbour_core
        harbour_rs
        harbour_warnings
        harbour_sanitizers
)

if(WIN32 AND HARBOUR_HAS_SKIA)
    add_executable(harbour WIN32
        ui/platform/win32_window.cpp
        ui/platform/d3d12_skia_backend.cpp
        ui/platform/windows_integration.cpp
        ui/widgets/icons.cpp
        ui/widgets/widgets.cpp
        ui/widgets/piece_heatmap.cpp
        ui/dialogs/about_dialog.cpp
        ui/dialogs/add_torrent_dialog.cpp
        ui/dialogs/create_torrent_dialog.cpp
        ui/dialogs/label_dialog.cpp
        ui/dialogs/remove_torrent_dialog.cpp
        ui/dialogs/rss_dialog.cpp
        ui/dialogs/search_dialog.cpp
        ui/dialogs/settings_dialog.cpp
        ui/dialogs/settings_dialog_input.cpp
        ui/dialogs/settings_dialog_tabs.cpp
        ui/dialogs/statistics_dialog.cpp
        ui/dialogs/torrent_options_dialog.cpp
        ui/dialogs/update_dialog.cpp
        ui/app.cpp
        ui/app_dialogs.cpp
        ui/app_input.cpp
        ui/app_menus.cpp
        ui/app_render.cpp
        ui/main.cpp
        ui/platform/harbour.rc
        ui/platform/harbour.manifest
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
