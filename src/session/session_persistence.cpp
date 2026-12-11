#include "session/session.hpp"

#include <filesystem>
#include <fstream>

#include "storage/piece_mapper.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

namespace {

void AtomicWriteBytes(const std::filesystem::path& target, std::span<const std::byte> data) {
    std::error_code ec;
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
    }
    const auto tmp = std::filesystem::path(target.string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return;
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out)
            return;
    }
    std::filesystem::rename(tmp, target, ec);
}

std::vector<std::byte> ReadBytesFromFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return in ? buf : std::vector<std::byte>{};
}

bool ValidateResumeAgainstDisk(const TorrentMeta& meta, const ResumeData& resume,
                               const std::filesystem::path& save_path) {
    if (resume.have_pieces.size() != meta.PieceCount()) {
        return false;
    }
    const PieceMapper mapper(meta);
    bool any_have = false;
    for (std::uint32_t p = 0; p < meta.PieceCount(); ++p) {
        if (!resume.have_pieces[p])
            continue;
        any_have = true;
        const auto slices = mapper.MapPieceRange(p, 0U, meta.PieceSize(p));
        for (const auto& s : slices) {
            if (s.is_pad) {
                continue;
            }
            const FilePriority prio = s.file_index < resume.file_priorities.size()
                                          ? resume.file_priorities[s.file_index]
                                          : FilePriority::Normal;
            if (prio == FilePriority::Skip)
                continue;
            std::filesystem::path fpath = save_path / meta.files[s.file_index].relative_path;
            std::error_code ec;
            if (!std::filesystem::exists(fpath, ec) && resume.uses_incomplete_ext) {
                std::filesystem::path inc_path = fpath;
                inc_path += ".!hb";
                if (std::filesystem::exists(inc_path, ec)) {
                    fpath = std::move(inc_path);
                }
            }
            if (!std::filesystem::exists(fpath, ec)) {
                return false;
            }
            const auto fsz = std::filesystem::file_size(fpath, ec);
            if (ec || fsz < s.file_offset + s.length) {
                return false;
            }
        }
    }
    return any_have;
}

} // namespace

void Session::SaveTorrentFiles(const TorrentSession& ts) {
    if (settings_.state_dir.empty()) {
        return;
    }
    const std::string hex = ToHex(ts.Hash());
    const auto tdir = settings_.state_dir / "torrents";
    AtomicWriteBytes(tdir / (hex + ".resume"), EncodeResumeData(ts.BuildResumeData()));
    if (ts.Meta().has_value()) {
        const auto tpath = tdir / (hex + ".torrent");
        if (!std::filesystem::exists(tpath)) {
            if (auto bytes = harbour::ExportTorrentBytes(*ts.Meta()); bytes && !bytes->empty()) {
                AtomicWriteBytes(tpath, *bytes);
            }
        }
    }
}

void Session::DeleteTorrentStateFiles(const InfoHash& hash) {
    if (settings_.state_dir.empty()) {
        return;
    }
    const std::string hex = ToHex(hash);
    const auto tdir = settings_.state_dir / "torrents";
    std::error_code ec;
    std::filesystem::remove(tdir / (hex + ".resume"), ec);
    std::filesystem::remove(tdir / (hex + ".torrent"), ec);
}

void Session::SaveDhtState() const {
    if (settings_.state_dir.empty() || (!dht_ && !dht_v6_)) {
        return;
    }
    if (dht_) {
        std::vector<DhtNodeInfo> extra;
        if (dht_v6_) {
            extra = dht_v6_->ExportContacts(256U);
        }
        const auto bytes = dht_->EncodeState(extra);
        AtomicWriteBytes(settings_.state_dir / "dht_state.bencode", bytes);
    } else if (dht_v6_) {
        const auto bytes = dht_v6_->EncodeState();
        AtomicWriteBytes(settings_.state_dir / "dht_state.bencode", bytes);
    }
}

std::optional<DhtPersistedState> Session::LoadDhtState() const {
    if (settings_.state_dir.empty()) {
        return std::nullopt;
    }
    const auto path = settings_.state_dir / "dht_state.bencode";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return std::nullopt;
    }
    const auto bytes = ReadBytesFromFile(path);
    if (bytes.empty()) {
        return std::nullopt;
    }
    auto decoded = DhtNode::DecodeState(bytes);
    if (!decoded) {
        return std::nullopt;
    }
    return *decoded;
}

void Session::LoadStatsState() {
    if (settings_.state_dir.empty()) {
        lifetime_stats_.session_count = 1ULL;
        return;
    }
    const auto path = settings_.state_dir / "stats.dat";
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        const auto bytes = ReadBytesFromFile(path);
        if (!bytes.empty()) {
            if (auto decoded = DecodeLifetimeStats(bytes); decoded.has_value()) {
                lifetime_stats_ = *decoded;
            }
        }
    }
    ++lifetime_stats_.session_count;
}

void Session::SaveStatsState() const {
    if (settings_.state_dir.empty()) {
        return;
    }
    AtomicWriteBytes(settings_.state_dir / "stats.dat", EncodeLifetimeStats(lifetime_stats_));
}

void Session::LoadRssState() {
    rss_feeds_.clear();
    rss_rules_.clear();
    if (settings_.state_dir.empty()) {
        return;
    }
    const auto path = settings_.state_dir / "rss.dat";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return;
    }
    const auto bytes = ReadBytesFromFile(path);
    if (bytes.empty()) {
        return;
    }
    if (auto decoded = DecodeRssState(bytes); decoded.has_value()) {
        for (auto& cfg : decoded->feeds) {
            RssFeedRuntime rt;
            rt.config = std::move(cfg);
            rt.status = rt.config.enabled ? "Idle" : "Disabled";
            rss_feeds_.push_back(std::move(rt));
        }
        rss_rules_ = std::move(decoded->rules);
    }
}

void Session::SaveRssState() const {
    if (settings_.state_dir.empty()) {
        return;
    }
    RssPersistedState state;
    state.feeds.reserve(rss_feeds_.size());
    for (const auto& rt : rss_feeds_) {
        state.feeds.push_back(rt.config);
    }
    state.rules = rss_rules_;
    AtomicWriteBytes(settings_.state_dir / "rss.dat", EncodeRssState(state));
}

void Session::SaveAllState() {
    if (settings_.state_dir.empty()) {
        return;
    }
    AtomicWriteBytes(settings_.state_dir / "settings.dat", EncodeSettings(CurrentSettings()));
    SaveStatsState();
    SaveRssState();
    SaveDhtState();
    for (const auto& [_, ts] : torrents_) {
        SaveTorrentFiles(*ts);
    }
}

void Session::LoadPersistedState() {
    LoadStatsState();
    LoadRssState();
    if (settings_.state_dir.empty()) {
        return;
    }
    const auto tdir = settings_.state_dir / "torrents";
    std::error_code ec;
    if (!std::filesystem::exists(tdir, ec)) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(tdir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".torrent") {
            continue;
        }
        const auto tbytes = ReadBytesFromFile(entry.path());
        auto meta = ParseTorrentBytes(tbytes);
        if (!meta || FindTorrentByHash(meta->info_hash) != nullptr) {
            continue;
        }

        const auto rpath = entry.path().parent_path() / (meta->InfoHashHex() + ".resume");
        std::optional<ResumeData> resume;
        std::filesystem::path save_path = settings_.download_dir;
        std::vector<FilePriority> prios;

        if (std::filesystem::exists(rpath, ec)) {
            const auto rbytes = ReadBytesFromFile(rpath);
            if (auto rdec = DecodeResumeData(rbytes); rdec.has_value()) {
                if (!rdec->save_path.empty()) {
                    save_path = rdec->save_path;
                }
                prios = rdec->file_priorities;
                for (const auto& [root_hash, layer] : rdec->piece_layers) {
                    if (!meta->piece_layers.contains(root_hash)) {
                        meta->piece_layers.emplace(root_hash, layer);
                    }
                }
                if (!ValidateResumeAgainstDisk(*meta, *rdec, save_path)) {
                    rdec->have_pieces.clear();
                }
                resume = std::move(*rdec);
            }
        }

        const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
        const auto tiers = meta->tracker_tiers;
        auto ts = std::make_unique<TorrentSession>(id, meta->info_hash, meta->name,
                                                   std::move(save_path), tiers, local_peer_id_,
                                                   settings_, *disk_, *trackers_, *poller_);
        WireTorrentCallbacks(*ts);
        ts->InitializeWithMeta(std::move(*meta), std::move(prios), std::move(resume));
        if (!ts->IsPrivate()) {
            StartDhtLookups(ts->Hash(), ts->SecondarySwarmHash());
        }
        torrents_.insert_or_assign(id, std::move(ts));
    }
    RebalanceQueue();
}

} // namespace harbour
