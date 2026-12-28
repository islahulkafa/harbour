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
            ts->SetAutoTmm(c->auto_tmm);
            ts->SetCompletionModeOverride(c->completion_mode);
            ts->SetQueuePosition(NextQueuePosition());
            ts->InitializeWithMeta(std::move(c->meta), std::move(c->priorities));
            if (c->start_paused) {
                ts->Pause();
            }
            log_.Append(LogLevel::Info, LogCategory::Torrent,
                        std::format("Added torrent: {}", ts->Name()));
            if (!ts->IsPrivate()) {
                StartDhtLookups(ts->Hash(), ts->SecondarySwarmHash());
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (auto* c = std::get_if<CmdAddMagnet>(&cmd)) {
            if (FindTorrentByHash(c->magnet.info_hash) != nullptr ||
                (c->magnet.info_hash_v2.has_value() &&
                 FindTorrentByHash(TruncateV2InfoHash(*c->magnet.info_hash_v2)) != nullptr)) {
                continue;
            }
            auto ts = CreateMagnetTorrentSession(c->id, c->magnet, std::move(c->save_path),
                                                 std::move(c->category));
            ts->SetAutoTmm(c->auto_tmm);
            ts->SetCompletionModeOverride(c->completion_mode);
            if (c->start_paused) {
                ts->Pause();
            }
            StartDhtLookups(ts->Hash(), ts->SecondarySwarmHash());
            log_.Append(LogLevel::Info, LogCategory::Torrent,
                        std::format("Added magnet: {}", ts->Name()));
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (const auto* c = std::get_if<CmdPause>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Pause();
                log_.Append(LogLevel::Info, LogCategory::Torrent,
                            std::format("Paused: {}", it->second->Name()));
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdResume>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Resume();
                log_.Append(LogLevel::Info, LogCategory::Torrent,
                            std::format("Resumed: {}", it->second->Name()));
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdRemove>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                const InfoHash h = it->second->Hash();
                log_.Append(LogLevel::Info, LogCategory::Torrent,
                            std::format("Removed{}: {}", c->delete_files ? " (with files)" : "",
                                        it->second->Name()));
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
                if (!it->second->IsPrivate()) {
                    StartDhtLookups(it->second->Hash(), it->second->SecondarySwarmHash());
                }
            }
        } else if (const auto* c = std::get_if<CmdForceScrape>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->RequestTrackerScrape();
            }
        } else if (auto* c = std::get_if<CmdMoveStorage>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetAutoTmm(false);
                it->second->MoveStorage(std::move(c->new_save_path));
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetTorrentCategory>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetCategory(c->category);
                if (it->second->IsAutoTmm()) {
                    RelocateAutoTmmTorrent(*it->second);
                }
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdSetAutoTmm>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetAutoTmm(c->enabled);
                if (c->enabled) {
                    RelocateAutoTmmTorrent(*it->second);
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
                const std::string cat_name = c->category.name;
                {
                    std::scoped_lock lock(settings_mutex_);
                    auto it = std::ranges::find_if(settings_.categories,
                                                   [&](const CategoryConfig& existing) {
                                                       return existing.name == c->category.name;
                                                   });
                    if (it != settings_.categories.end()) {
                        it->save_path = std::move(c->category.save_path);
                    } else {
                        settings_.categories.push_back(std::move(c->category));
                    }
                }
                for (auto& [_, ts] : torrents_) {
                    if (ts->IsAutoTmm() && ts->Category() == cat_name) {
                        RelocateAutoTmmTorrent(*ts);
                    }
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
                    if (ts->IsAutoTmm()) {
                        RelocateAutoTmmTorrent(*ts);
                    }
                    SaveTorrentFiles(*ts);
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
        } else if (const auto* c = std::get_if<CmdRequestHolepunch>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                (void)it->second->RequestHolepunch(c->relay, c->target);
            }
        } else if (const auto* c = std::get_if<CmdBanIp>(&cmd)) {
            if (auto parsed_ip = IpAddress::Parse(c->ip); parsed_ip.has_value()) {
                const std::string canonical = parsed_ip->ToString();
                {
                    std::scoped_lock lock(settings_mutex_);
                    if (std::ranges::find(settings_.banned_ips, canonical) ==
                        settings_.banned_ips.end()) {
                        settings_.banned_ips.push_back(canonical);
                    }
                }
                ApplyNetworkSettings();
                log_.Append(LogLevel::Warning, LogCategory::Network,
                            std::format("Banned peer IP: {}", canonical));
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
            log_.Append(LogLevel::Info, LogCategory::Automation,
                        c->enabled ? "Alt-Speed enabled manually" : "Alt-Speed disabled manually");
            PublishSnapshot();
        } else if (const auto* c = std::get_if<CmdSetGlobalRateLimits>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                if (c->dl_bps.has_value()) {
                    settings_.download_limit_bps = *c->dl_bps;
                }
                if (c->ul_bps.has_value()) {
                    settings_.upload_limit_bps = *c->ul_bps;
                }
            }
            ApplyEffectiveRateLimits();
            PublishSnapshot();
        } else if (const auto* c = std::get_if<CmdSetCompletionMode>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetCompletionModeOverride(c->mode);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetSeedingOverrides>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSeedingOverrides(c->ratio, c->time_min);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdUpdateSettings>(&cmd)) {
            bool anon_changed = false;
            {
                std::scoped_lock lock(settings_mutex_);
                anon_changed = (settings_.anonymous_mode != c->settings.anonymous_mode);
                settings_ = std::move(c->settings);
            }
            if (anon_changed) {
                RegeneratePeerId();
            }
            for (auto& [_, ts] : torrents_) {
                if (anon_changed) {
                    ts->SetLocalPeerId(local_peer_id_);
                }
                if (ts->IsAutoTmm()) {
                    RelocateAutoTmmTorrent(*ts);
                }
            }
            scheduler_.Configure(settings_.alt_speed);
            (void)scheduler_.Evaluate(std::chrono::system_clock::now());
            ApplyEffectiveRateLimits();
            ApplyNetworkSettings();
            need_rebalance = true;
        } else if (std::get_if<CmdClearLog>(&cmd) != nullptr) {
            log_.Clear();
            PublishSnapshot();
        } else if (std::get_if<CmdResetLifetimeStats>(&cmd) != nullptr) {
            lifetime_stats_ = LifetimeStats{.session_count = 1ULL};
            SaveStatsState();
            log_.Append(LogLevel::Info, LogCategory::Session, "Reset all-time statistics");
            PublishSnapshot();
        } else if (const auto* c = std::get_if<CmdStartMetadataPreview>(&cmd)) {
            if (metadata_preview_) {
                metadata_preview_->ShutdownAllPeers();
                trackers_->UnregisterTorrent(0U);
                metadata_preview_.reset();
            }
            cached_preview_hash_.clear();
            cached_preview_meta_.reset();
            if (auto magnet = ParseMagnetUri(c->magnet_uri); magnet.has_value()) {
                metadata_preview_ =
                    CreateMagnetTorrentSession(0U, *magnet, settings_.download_dir, {});
                metadata_preview_->SetMetadataPreviewOnly(true);
                StartDhtLookups(metadata_preview_->Hash(), metadata_preview_->SecondarySwarmHash());
            }
        } else if (std::get_if<CmdCancelMetadataPreview>(&cmd) != nullptr) {
            if (metadata_preview_) {
                metadata_preview_->ShutdownAllPeers();
                trackers_->UnregisterTorrent(0U);
                metadata_preview_.reset();
            }
            cached_preview_hash_.clear();
            cached_preview_meta_.reset();
        } else if (const auto* c = std::get_if<CmdAddRssFeed>(&cmd)) {
            if (!c->url.empty()) {
                auto it = std::ranges::find_if(
                    rss_feeds_, [&](const RssFeedRuntime& f) { return f.config.url == c->url; });
                if (it == rss_feeds_.end()) {
                    RssFeedRuntime rt;
                    rt.config.url = c->url;
                    rt.config.refresh_minutes = std::max<std::uint32_t>(1U, c->refresh_minutes);
                    rt.config.enabled = true;
                    rt.updating = true;
                    rt.status = "Updating...";
                    rt.last_poll = std::chrono::steady_clock::now();
                    rss_feeds_.push_back(std::move(rt));
                    if (rss_) {
                        rss_->RequestFeedFetch(c->url);
                    }
                    SaveRssState();
                    PublishSnapshot();
                }
            }
        } else if (const auto* c = std::get_if<CmdRemoveRssFeed>(&cmd)) {
            std::erase_if(rss_feeds_,
                          [&](const RssFeedRuntime& f) { return f.config.url == c->url; });
            SaveRssState();
            PublishSnapshot();
        } else if (const auto* c = std::get_if<CmdRefreshRssFeed>(&cmd)) {
            const auto now = std::chrono::steady_clock::now();
            for (auto& feed : rss_feeds_) {
                if ((c->url.empty() || feed.config.url == c->url) && !feed.updating) {
                    feed.updating = true;
                    feed.status = "Updating...";
                    feed.last_poll = now;
                    if (rss_) {
                        rss_->RequestFeedFetch(feed.config.url);
                    }
                }
            }
            PublishSnapshot();
        } else if (auto* c = std::get_if<CmdUpsertRssRule>(&cmd)) {
            if (!c->rule.name.empty()) {
                auto it = std::ranges::find_if(
                    rss_rules_, [&](const RssRule& r) { return r.name == c->rule.name; });
                if (it != rss_rules_.end()) {
                    auto prev_eps = std::move(it->downloaded_episodes);
                    *it = std::move(c->rule);
                    if (it->downloaded_episodes.empty()) {
                        it->downloaded_episodes = std::move(prev_eps);
                    }
                } else {
                    rss_rules_.push_back(std::move(c->rule));
                }
                for (auto& feed : rss_feeds_) {
                    EvaluateRssRulesForFeed(feed);
                }
                SaveRssState();
                PublishSnapshot();
            }
        } else if (const auto* c = std::get_if<CmdRemoveRssRule>(&cmd)) {
            std::erase_if(rss_rules_, [&](const RssRule& r) { return r.name == c->name; });
            SaveRssState();
            PublishSnapshot();
        } else if (const auto* c = std::get_if<CmdDownloadRssArticle>(&cmd)) {
            for (auto& feed : rss_feeds_) {
                if (feed.config.url != c->feed_url) {
                    continue;
                }
                for (auto& art : feed.articles) {
                    if (art.guid == c->guid && !art.torrent_url.empty()) {
                        std::string prefix =
                            art.torrent_url.substr(0, std::min<std::size_t>(7U, art.torrent_url.size()));
                        for (char& ch : prefix) {
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        }
                        if (prefix == "magnet:") {
                            const auto target_dir = ResolveAutoTmmPath({}, settings_.categories,
                                                                       settings_.download_dir);
                            if (AddMagnet(art.torrent_url, target_dir, {},
                                          settings_.default_auto_tmm, false)
                                    .has_value()) {
                                art.downloaded = true;
                                if (std::ranges::find(feed.config.seen_guids, art.guid) ==
                                    feed.config.seen_guids.end()) {
                                    feed.config.seen_guids.push_back(art.guid);
                                }
                                SaveRssState();
                                PublishSnapshot();
                            }
                        } else {
                            // Only mark downloaded after the HTTP download parses and adds cleanly.
                            IngestRssTarget(feed.config.url, art.guid, art.torrent_url, {}, {},
                                            false);
                        }
                        break;
                    }
                }
                break;
            }
        } else if (const auto* c = std::get_if<CmdSetRssArticleDownloaded>(&cmd)) {
            for (auto& feed : rss_feeds_) {
                if (feed.config.url != c->feed_url) {
                    continue;
                }
                if (c->downloaded) {
                    if (std::ranges::find(feed.config.seen_guids, c->guid) ==
                        feed.config.seen_guids.end()) {
                        feed.config.seen_guids.push_back(c->guid);
                        if (feed.config.seen_guids.size() > 500U) {
                            feed.config.seen_guids.erase(feed.config.seen_guids.begin());
                        }
                    }
                } else {
                    std::erase(feed.config.seen_guids, c->guid);
                }
                for (auto& art : feed.articles) {
                    if (art.guid == c->guid) {
                        art.downloaded = c->downloaded;
                        break;
                    }
                }
                SaveRssState();
                PublishSnapshot();
                break;
            }
        }
    }
    if (need_rebalance) {
        RebalanceQueue();
    }
}

void Session::RelocateAutoTmmTorrent(TorrentSession& ts) {
    const std::filesystem::path target =
        ResolveAutoTmmPath(ts.Category(), settings_.categories, settings_.download_dir);
    if (!target.empty() && target != ts.SavePath()) {
        ts.MoveStorage(target);
    }
}

void Session::IngestRssTarget(std::string feed_url, std::string guid, std::string torrent_url,
                              std::string category, std::string save_path, bool add_paused) {
    std::string prefix = torrent_url.substr(0, std::min<std::size_t>(7U, torrent_url.size()));
    for (char& ch : prefix) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    const std::filesystem::path target_dir =
        save_path.empty()
            ? ResolveAutoTmmPath(category, settings_.categories, settings_.download_dir)
            : std::filesystem::path(save_path);
    const std::optional<bool> tmm_opt = save_path.empty()
                                            ? std::optional<bool>(settings_.default_auto_tmm)
                                            : std::optional<bool>(false);
    if (prefix == "magnet:") {
        (void)AddMagnet(torrent_url, target_dir, category, tmm_opt, add_paused);
        return;
    }
    if (rss_) {
        rss_->RequestTorrentDownload(std::move(feed_url), std::move(guid), std::move(torrent_url),
                                     std::move(category), std::move(save_path), add_paused);
    }
}

void Session::EvaluateRssRulesForFeed(RssFeedRuntime& feed) {
    for (auto& art : feed.articles) {
        if (std::ranges::find(feed.config.seen_guids, art.guid) != feed.config.seen_guids.end()) {
            art.downloaded = true;
            continue;
        }
        for (auto& rule : rss_rules_) {
            if (!MatchesRssRule(rule, feed.config.url, art)) {
                continue;
            }
            std::string lower_url = art.torrent_url;
            for (char& ch : lower_url) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            const bool is_magnet = lower_url.starts_with("magnet:");
            const bool is_torrent_url = lower_url.find(".torrent") != std::string::npos;
            if (!is_magnet && !is_torrent_url) {
                continue;
            }
            if (is_magnet) {
                const std::filesystem::path target_dir =
                    rule.save_path.empty()
                        ? ResolveAutoTmmPath(rule.category, settings_.categories,
                                             settings_.download_dir)
                        : std::filesystem::path(rule.save_path);
                const std::optional<bool> tmm_opt =
                    rule.save_path.empty() ? std::optional<bool>(settings_.default_auto_tmm)
                                           : std::optional<bool>(false);
                if (!AddMagnet(art.torrent_url, target_dir, rule.category, tmm_opt, rule.add_paused)
                         .has_value()) {
                    continue;
                }
                art.downloaded = true;
                feed.config.seen_guids.push_back(art.guid);
                if (feed.config.seen_guids.size() > 500U) {
                    feed.config.seen_guids.erase(feed.config.seen_guids.begin());
                }
                if (rule.smart_episode_filter) {
                    if (const auto ep = ExtractEpisodeId(art.title); ep.has_value()) {
                        rule.downloaded_episodes.push_back(*ep);
                        if (rule.downloaded_episodes.size() > 500U) {
                            rule.downloaded_episodes.erase(rule.downloaded_episodes.begin());
                        }
                    }
                }
            } else {
                // Record smart-episode match immediately to avoid duplicate downloads in the same
                // refresh, while leaving art.downloaded false until the download succeeds.
                if (rule.smart_episode_filter) {
                    if (const auto ep = ExtractEpisodeId(art.title); ep.has_value()) {
                        rule.downloaded_episodes.push_back(*ep);
                        if (rule.downloaded_episodes.size() > 500U) {
                            rule.downloaded_episodes.erase(rule.downloaded_episodes.begin());
                        }
                    }
                }
                if (rss_) {
                    rss_->RequestTorrentDownload(feed.config.url, art.guid, art.torrent_url,
                                                 rule.category, rule.save_path, rule.add_paused);
                }
            }
            log_.Append(LogLevel::Info, LogCategory::Session,
                        std::format("RSS rule '{}' matched: {}", rule.name, art.title));
            break;
        }
    }
}

std::unique_ptr<TorrentSession> Session::CreateMagnetTorrentSession(TorrentId id,
                                                                    const MagnetUri& magnet,
                                                                    std::filesystem::path save_path,
                                                                    std::string category) {
    std::vector<std::vector<std::string>> tiers;
    if (!magnet.trackers.empty()) {
        tiers.push_back(magnet.trackers);
    }
    std::string name = magnet.display_name.empty() ? ToHex(magnet.info_hash) : magnet.display_name;
    auto ts = std::make_unique<TorrentSession>(
        id, magnet.info_hash, std::move(name), std::move(save_path), std::move(tiers),
        local_peer_id_, settings_, *disk_, *trackers_, *poller_);
    ts->SetSwarmHashes(magnet.info_hash_v1, magnet.info_hash_v2);
    if (!magnet.select_only.empty()) {
        ts->SetMagnetSelectOnly(magnet.select_only);
    }
    WireTorrentCallbacks(*ts);
    ts->SetCategory(std::move(category));
    if (id != 0U) {
        ts->SetQueuePosition(NextQueuePosition());
    }
    if (!magnet.web_seeds.empty()) {
        ts->SetWebSeeds(magnet.web_seeds);
    }
    std::vector<Endpoint> hinted_eps;
    for (const auto& hint : magnet.peer_hints) {
        const std::size_t colon = hint.rfind(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string host = hint.substr(0, colon);
        if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
            host = host.substr(1, host.size() - 2);
        }
        std::uint16_t port = 0;
        const auto port_sv = std::string_view(hint).substr(colon + 1);
        auto [ptr, ec] = std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), port);
        if (ec == std::errc{} && port > 0U) {
            if (auto ip = IpAddress::Parse(host); ip.has_value()) {
                hinted_eps.push_back(Endpoint{*ip, port});
            }
        }
    }
    ts->AddCandidatePeers(hinted_eps);
    return ts;
}

} // namespace harbour
