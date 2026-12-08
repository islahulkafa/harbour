#include "session/session.hpp"

#include <charconv>
#include <chrono>
#include <ranges>

#include "storage/piece_mapper.hpp"

namespace harbour {

void Session::ProcessCommands() {
    std::vector<Command> batch;
    {
        std::scoped_lock lock(cmd_mutex_);
        batch.swap(commands_);
    }

    bool need_rebalance = false;
    for (auto& cmd : batch) {
        if (auto* c = std::get_if<CmdAddTorrent>(&cmd)) {
            if (FindTorrentByHash(c->meta.info_hash) != nullptr) {
                continue;
            }
            const auto tiers = c->meta.tracker_tiers;
            auto ts = std::make_unique<TorrentSession>(
                c->id, c->meta.info_hash, c->meta.name, std::move(c->save_path), tiers,
                local_peer_id_, settings_, *disk_, *trackers_, *poller_);
            WireTorrentCallbacks(*ts);
            ts->SetCategory(std::move(c->category));
            ts->SetQueuePosition(NextQueuePosition());
            ts->InitializeWithMeta(std::move(c->meta), std::move(c->priorities));
            if (dht_ && !ts->IsPrivate()) {
                dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
                if (const auto sec = ts->SecondarySwarmHash(); sec.has_value()) {
                    dht_->StartGetPeersLookup(*sec, bound_listen_port_.load(), true);
                }
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (auto* c = std::get_if<CmdAddMagnet>(&cmd)) {
            if (FindTorrentByHash(c->magnet.info_hash) != nullptr ||
                (c->magnet.info_hash_v2.has_value() &&
                 FindTorrentByHash(TruncateV2InfoHash(*c->magnet.info_hash_v2)) != nullptr)) {
                continue;
            }
            std::vector<std::vector<std::string>> tiers;
            if (!c->magnet.trackers.empty()) {
                tiers.push_back(c->magnet.trackers);
            }
            std::string name = c->magnet.display_name.empty() ? ToHex(c->magnet.info_hash)
                                                              : c->magnet.display_name;
            auto ts = std::make_unique<TorrentSession>(
                c->id, c->magnet.info_hash, std::move(name), std::move(c->save_path),
                std::move(tiers), local_peer_id_, settings_, *disk_, *trackers_, *poller_);
            ts->SetSwarmHashes(c->magnet.info_hash_v1, c->magnet.info_hash_v2);
            WireTorrentCallbacks(*ts);
            ts->SetCategory(std::move(c->category));
            ts->SetQueuePosition(NextQueuePosition());
            if (!c->magnet.web_seeds.empty()) {
                ts->SetWebSeeds(c->magnet.web_seeds);
            }
            std::vector<Endpoint> hinted_eps;
            for (const auto& hint : c->magnet.peer_hints) {
                const std::size_t colon = hint.rfind(':');
                if (colon == std::string::npos)
                    continue;
                std::string host = hint.substr(0, colon);
                if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
                    host = host.substr(1, host.size() - 2);
                }
                std::uint16_t port = 0;
                const auto port_sv = std::string_view(hint).substr(colon + 1);
                auto [ptr, ec] =
                    std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), port);
                if (ec == std::errc{} && port > 0U) {
                    if (auto ip = IpAddress::Parse(host); ip.has_value()) {
                        hinted_eps.push_back(Endpoint{*ip, port});
                    }
                }
            }
            ts->AddCandidatePeers(hinted_eps);
            if (dht_) {
                dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (const auto* c = std::get_if<CmdPause>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Pause();
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdResume>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Resume();
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdRemove>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                const InfoHash h = it->second->Hash();
                it->second->ShutdownAllPeers();
                trackers_->UnregisterTorrent(c->id);
                disk_->UnregisterTorrent(c->id);
                if (c->delete_files) {
                    it->second->DeletePayloadFiles();
                }
                torrents_.erase(it);
                DeleteTorrentStateFiles(h);
                need_rebalance = true;
            }
        } else if (auto* c = std::get_if<CmdSetPriorities>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetFilePriorities(std::move(c->priorities));
            }
        } else if (const auto* c = std::get_if<CmdSetSequential>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSequential(c->sequential);
            }
        } else if (const auto* c = std::get_if<CmdSetFirstLast>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetFirstLastPiecePriority(c->enabled);
            }
        } else if (const auto* c = std::get_if<CmdSetSuperSeeding>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSuperSeeding(c->enabled);
            }
        } else if (const auto* c = std::get_if<CmdRenameTorrent>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->RenameDisplay(c->new_name);
            }
        } else if (const auto* c = std::get_if<CmdRenameTorrentFile>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->RenameFile(c->file_index, c->new_relative_path);
            }
        } else if (const auto* c = std::get_if<CmdExportTorrent>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                c->promise->set_value(it->second->ExportTorrentBytes());
            } else {
                c->promise->set_value(MakeError(ErrorCode::NotFound, "Torrent not found"));
            }
        } else if (const auto* c = std::get_if<CmdForceRecheck>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->ForceRecheck();
            }
        } else if (const auto* c = std::get_if<CmdForceReannounce>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->ForceReannounce(bound_listen_port_.load());
                if (dht_ && !it->second->IsPrivate()) {
                    dht_->StartGetPeersLookup(it->second->Hash(), bound_listen_port_.load(), true);
                }
            }
        } else if (auto* c = std::get_if<CmdMoveStorage>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->MoveStorage(std::move(c->new_save_path));
            }
        } else if (auto* c = std::get_if<CmdSetTorrentCategory>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetCategory(c->category);
                if (!c->category.empty()) {
                    for (const auto& cat : settings_.categories) {
                        if (cat.name == c->category && !cat.save_path.empty() &&
                            cat.save_path != it->second->SavePath()) {
                            it->second->MoveStorage(cat.save_path);
                            break;
                        }
                    }
                }
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdAddTorrentTag>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->AddTag(c->tag);
                if (!c->tag.empty()) {
                    std::scoped_lock lock(settings_mutex_);
                    if (std::ranges::find(settings_.tags, c->tag) == settings_.tags.end()) {
                        settings_.tags.push_back(c->tag);
                    }
                }
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdRemoveTorrentTag>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->RemoveTag(c->tag);
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdMoveTorrentQueue>(&cmd)) {
            std::vector<TorrentSession*> ordered;
            ordered.reserve(torrents_.size());
            for (auto& [_, ts] : torrents_) {
                ordered.push_back(ts.get());
            }
            std::sort(ordered.begin(), ordered.end(),
                      [](const TorrentSession* a, const TorrentSession* b) {
                          return a->QueuePosition() < b->QueuePosition();
                      });
            auto it = std::ranges::find_if(
                ordered, [tid = c->id](const TorrentSession* ts) { return ts->Id() == tid; });
            if (it != ordered.end()) {
                const std::size_t idx =
                    static_cast<std::size_t>(std::distance(ordered.begin(), it));
                if (c->move == QueueMove::Top && idx > 0U) {
                    TorrentSession* ptr = ordered[idx];
                    ordered.erase(ordered.begin() + static_cast<std::ptrdiff_t>(idx));
                    ordered.insert(ordered.begin(), ptr);
                } else if (c->move == QueueMove::Up && idx > 0U) {
                    std::swap(ordered[idx], ordered[idx - 1U]);
                } else if (c->move == QueueMove::Down && idx + 1U < ordered.size()) {
                    std::swap(ordered[idx], ordered[idx + 1U]);
                } else if (c->move == QueueMove::Bottom && idx + 1U < ordered.size()) {
                    TorrentSession* ptr = ordered[idx];
                    ordered.erase(ordered.begin() + static_cast<std::ptrdiff_t>(idx));
                    ordered.push_back(ptr);
                }
                for (std::size_t i = 0; i < ordered.size(); ++i) {
                    ordered[i]->SetQueuePosition(static_cast<std::uint32_t>(i + 1U));
                }
                need_rebalance = true;
            }
        } else if (auto* c = std::get_if<CmdAddCategory>(&cmd)) {
            if (!c->category.name.empty()) {
                std::scoped_lock lock(settings_mutex_);
                auto it =
                    std::ranges::find_if(settings_.categories, [&](const CategoryConfig& existing) {
                        return existing.name == c->category.name;
                    });
                if (it != settings_.categories.end()) {
                    it->save_path = std::move(c->category.save_path);
                } else {
                    settings_.categories.push_back(std::move(c->category));
                }
            }
        } else if (const auto* c = std::get_if<CmdRemoveCategory>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                std::erase_if(settings_.categories,
                              [&](const CategoryConfig& cat) { return cat.name == c->name; });
            }
            for (auto& [_, ts] : torrents_) {
                if (ts->Category() == c->name) {
                    ts->SetCategory({});
                }
            }
        } else if (auto* c = std::get_if<CmdAddGlobalTag>(&cmd)) {
            if (!c->tag.empty()) {
                std::scoped_lock lock(settings_mutex_);
                if (std::ranges::find(settings_.tags, c->tag) == settings_.tags.end()) {
                    settings_.tags.push_back(std::move(c->tag));
                }
            }
        } else if (const auto* c = std::get_if<CmdRemoveGlobalTag>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                std::erase(settings_.tags, c->tag);
            }
            for (auto& [_, ts] : torrents_) {
                ts->RemoveTag(c->tag);
            }
        } else if (const auto* c = std::get_if<CmdSetRateLimits>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetRateLimits(c->dl_bps, c->ul_bps);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetTrackers>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetTrackers(std::move(c->tiers));
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetWebSeeds>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetWebSeeds(std::move(c->urls));
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdAddPeer>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->AddManualPeer(c->ep);
            }
        } else if (const auto* c = std::get_if<CmdBanIp>(&cmd)) {
            if (auto parsed_ip = IpAddress::Parse(c->ip); parsed_ip && parsed_ip->IsV4()) {
                {
                    std::scoped_lock lock(settings_mutex_);
                    if (std::ranges::find(settings_.banned_ips, c->ip) ==
                        settings_.banned_ips.end()) {
                        settings_.banned_ips.push_back(c->ip);
                    }
                }
                ApplyNetworkSettings();
                for (auto& [_, ts] : torrents_) {
                    ts->DisconnectPeersByIp(*parsed_ip);
                }
            }
        } else if (std::get_if<CmdClearBannedIps>(&cmd) != nullptr) {
            {
                std::scoped_lock lock(settings_mutex_);
                settings_.banned_ips.clear();
            }
            ApplyNetworkSettings();
        } else if (auto* c = std::get_if<CmdSetAltSpeed>(&cmd)) {
            scheduler_.SetManualOverride(c->enabled);
            {
                std::scoped_lock lock(settings_mutex_);
                settings_.alt_speed.enabled = c->enabled;
            }
            ApplyEffectiveRateLimits();
            PublishSnapshot();
        } else if (auto* c = std::get_if<CmdSetSeedingOverrides>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSeedingOverrides(c->ratio, c->time_min);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdUpdateSettings>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                settings_ = std::move(c->settings);
            }
            scheduler_.Configure(settings_.alt_speed);
            (void)scheduler_.Evaluate(std::chrono::system_clock::now());
            ApplyEffectiveRateLimits();
            ApplyNetworkSettings();
            need_rebalance = true;
        }
    }
    if (need_rebalance) {
        RebalanceQueue();
    }
}

} // namespace harbour
