#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

#include "crypto/error.hpp"
#include "dht/dht_node.hpp"
#include "peer/peer_connection.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "session/lsd_service.hpp"
#include "session/port_mapper.hpp"
#include "session/settings.hpp"
#include "session/snapshot.hpp"
#include "session/torrent_session.hpp"
#include "storage/disk_manager.hpp"
#include "swarm/rate_limiter.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/tracker_manager.hpp"

namespace harbour {

class Session {
public:
    explicit Session(SessionSettings settings = {});
    ~Session() noexcept;

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    [[nodiscard]] Result<void> Start();
    void Stop() noexcept;

    [[nodiscard]] std::uint16_t ListenPort() const noexcept { return bound_listen_port_.load(); }
    void SetSnapshotCallback(std::function<void()> callback);

    [[nodiscard]] Result<TorrentId> AddTorrentBytes(
        std::span<const std::byte> torrent_bytes,
        std::filesystem::path save_path = {},
        std::vector<FilePriority> priorities = {}
    );
    [[nodiscard]] Result<TorrentId> AddTorrentFile(
        const std::filesystem::path& torrent_path,
        std::filesystem::path save_path = {},
        std::vector<FilePriority> priorities = {}
    );
    [[nodiscard]] Result<TorrentId> AddMagnet(
        std::string_view magnet_uri,
        std::filesystem::path save_path = {}
    );

    void PauseTorrent(TorrentId id);
    void ResumeTorrent(TorrentId id);
    void RemoveTorrent(TorrentId id, bool delete_files = false);
    void SetFilePriorities(TorrentId id, std::vector<FilePriority> priorities);
    void SetSequential(TorrentId id, bool sequential);
    void ForceRecheck(TorrentId id);
    void ForceReannounce(TorrentId id);
    void MoveStorage(TorrentId id, std::filesystem::path new_save_path);
    void UpdateSettings(SessionSettings settings);

    [[nodiscard]] std::shared_ptr<const SessionSnapshot> GetSnapshot() const;
    [[nodiscard]] SessionSettings CurrentSettings() const;

private:
    struct CmdAddTorrent {
        TorrentId id{0};
        TorrentMeta meta;
        std::filesystem::path save_path;
        std::vector<FilePriority> priorities;
    };
    struct CmdAddMagnet {
        TorrentId id{0};
        MagnetUri magnet;
        std::filesystem::path save_path;
    };
    struct CmdPause { TorrentId id{0}; };
    struct CmdResume { TorrentId id{0}; };
    struct CmdRemove { TorrentId id{0}; bool delete_files{false}; };
    struct CmdSetPriorities { TorrentId id{0}; std::vector<FilePriority> priorities; };
    struct CmdSetSequential { TorrentId id{0}; bool sequential{false}; };
    struct CmdForceRecheck { TorrentId id{0}; };
    struct CmdForceReannounce { TorrentId id{0}; };
    struct CmdMoveStorage { TorrentId id{0}; std::filesystem::path new_save_path; };
    struct CmdUpdateSettings { SessionSettings settings; };

    using Command = std::variant<
        CmdAddTorrent,
        CmdAddMagnet,
        CmdPause,
        CmdResume,
        CmdRemove,
        CmdSetPriorities,
        CmdSetSequential,
        CmdForceRecheck,
        CmdForceReannounce,
        CmdMoveStorage,
        CmdUpdateSettings
    >;

    void EnqueueCommand(Command cmd);
    void ReactorLoop(std::stop_token stop_token);
    void ProcessCommands();
    void AcceptInbound();
    void ProcessPendingInbound(NativeSocketHandle handle, PollEvents events);
    void PublishSnapshot();
    void LoadPersistedState();
    void SaveAllState();
    void SaveTorrentFiles(const TorrentSession& ts);
    void DeleteTorrentStateFiles(const InfoHash& hash);
    [[nodiscard]] TorrentSession* FindTorrentByHash(const InfoHash& hash);

    mutable std::mutex settings_mutex_;
    SessionSettings settings_;
    std::array<std::byte, 20> local_peer_id_{};

    std::atomic<bool> started_{false};
    std::atomic<std::uint16_t> bound_listen_port_{0};
    std::atomic<TorrentId> next_torrent_id_{1};

    std::optional<Poller> poller_;
    std::optional<NativeSocket> listener_;
    std::unique_ptr<DhtNode> dht_;
    std::unique_ptr<LsdService> lsd_;
    std::unique_ptr<PortMapper> port_mapper_;
    std::unique_ptr<DiskManager> disk_;
    std::unique_ptr<TrackerManager> trackers_;

    std::unordered_map<TorrentId, std::unique_ptr<TorrentSession>> torrents_;
    std::unordered_map<NativeSocketHandle, std::unique_ptr<PeerConnection>> pending_inbound_;
    std::uint64_t next_inbound_id_{1000000};

    RateLimiter global_dl_limiter_;
    RateLimiter global_ul_limiter_;

    std::mutex cmd_mutex_;
    std::vector<Command> commands_;

    mutable std::mutex snapshot_mutex_;
    std::shared_ptr<const SessionSnapshot> snapshot_;
    std::function<void()> snapshot_callback_;

    std::jthread reactor_thread_;
};

} // namespace harbour
