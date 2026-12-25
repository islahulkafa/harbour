#include "session/settings.hpp"

#include <algorithm>

#include "bencode/bencode.hpp"
#include "platform/dpapi.hpp"

namespace harbour {

std::vector<std::byte> EncodeSettings(const SessionSettings& settings) {
    BencodeDict dict;
    dict.emplace("download_dir", BencodeValue{settings.download_dir.string()});
    dict.emplace("state_dir", BencodeValue{settings.state_dir.string()});
    dict.emplace("listen_port", BencodeValue{static_cast<std::int64_t>(settings.listen_port)});
    dict.emplace("max_conns_torrent",
                 BencodeValue{static_cast<std::int64_t>(settings.max_connections_per_torrent)});
    dict.emplace("max_conns_global",
                 BencodeValue{static_cast<std::int64_t>(settings.max_global_connections)});
    dict.emplace("dl_limit", BencodeValue{static_cast<std::int64_t>(settings.download_limit_bps)});
    dict.emplace("ul_limit", BencodeValue{static_cast<std::int64_t>(settings.upload_limit_bps)});
    dict.emplace("cache_bytes", BencodeValue{static_cast<std::int64_t>(settings.disk_cache_bytes)});
    dict.emplace("encryption", BencodeValue{static_cast<std::int64_t>(settings.encryption)});
    dict.emplace("transport_mode",
                 BencodeValue{static_cast<std::int64_t>(settings.transport_mode)});
    dict.emplace("proxy_enabled", BencodeValue{std::int64_t{settings.proxy.enabled ? 1 : 0}});
    dict.emplace("proxy_type", BencodeValue{static_cast<std::int64_t>(settings.proxy.type)});
    dict.emplace("proxy_host", BencodeValue{settings.proxy.host});
    dict.emplace("proxy_port", BencodeValue{static_cast<std::int64_t>(settings.proxy.port)});
    dict.emplace("proxy_user", BencodeValue{settings.proxy.username});
    if (!settings.proxy.password.empty()) {
        if (auto enc = ProtectUserSecret(settings.proxy.password, "harbour.proxy_pass");
            enc.has_value()) {
            dict.emplace(
                "proxy_pass_dpapi",
                BencodeValue{std::string(reinterpret_cast<const char*>(enc->data()), enc->size())});
        }
    }
    dict.emplace("proxy_leak_guard",
                 BencodeValue{std::int64_t{settings.proxy.strict_leak_guard ? 1 : 0}});
    dict.emplace("ip_filter_enabled",
                 BencodeValue{std::int64_t{settings.ip_filter.enabled ? 1 : 0}});
    dict.emplace("ip_filter_path", BencodeValue{settings.ip_filter.file_path.string()});
    dict.emplace("ip_filter_trackers",
                 BencodeValue{std::int64_t{settings.ip_filter.filter_trackers ? 1 : 0}});
    dict.emplace("enable_dht", BencodeValue{std::int64_t{settings.enable_dht ? 1 : 0}});
    dict.emplace("enable_pex", BencodeValue{std::int64_t{settings.enable_pex ? 1 : 0}});
    dict.emplace("enable_lsd", BencodeValue{std::int64_t{settings.enable_lsd ? 1 : 0}});
    dict.emplace("enable_port_mapping",
                 BencodeValue{std::int64_t{settings.enable_port_mapping ? 1 : 0}});
    dict.emplace("seed_ratio_milli",
                 BencodeValue{static_cast<std::int64_t>(settings.seed_ratio_limit * 1000.0)});
    dict.emplace("seed_time_limit_min",
                 BencodeValue{static_cast<std::int64_t>(settings.seed_time_limit_minutes)});
    dict.emplace("pause_on_complete", BencodeValue{std::int64_t{settings.pause_on_complete}});
    dict.emplace("seed_limit_action",
                 BencodeValue{static_cast<std::int64_t>(settings.seed_limit_action)});
    dict.emplace("queue_enabled", BencodeValue{std::int64_t{settings.queue.enabled ? 1 : 0}});
    dict.emplace("queue_max_dl",
                 BencodeValue{static_cast<std::int64_t>(settings.queue.max_active_downloads)});
    dict.emplace("queue_max_ul",
                 BencodeValue{static_cast<std::int64_t>(settings.queue.max_active_seeds)});
    dict.emplace("queue_max_total",
                 BencodeValue{static_cast<std::int64_t>(settings.queue.max_active_total)});
    BencodeList cat_list;
    for (const auto& cat : settings.categories) {
        if (cat.name.empty()) {
            continue;
        }
        BencodeDict cd;
        cd.emplace("name", BencodeValue{cat.name});
        cd.emplace("save_path", BencodeValue{cat.save_path.string()});
        cat_list.emplace_back(std::move(cd));
    }
    dict.emplace("categories", BencodeValue{std::move(cat_list)});
    BencodeList tag_list;
    for (const auto& t : settings.tags) {
        if (!t.empty()) {
            tag_list.emplace_back(t);
        }
    }
    dict.emplace("tags", BencodeValue{std::move(tag_list)});
    BencodeList ban_list;
    for (const auto& ip : settings.banned_ips) {
        if (!ip.empty()) {
            ban_list.emplace_back(ip);
        }
    }
    dict.emplace("banned_ips", BencodeValue{std::move(ban_list)});
    BencodeList wf_list;
    for (const auto& wf : settings.watch_folders) {
        if (wf.watch_dir.empty()) {
            continue;
        }
        BencodeDict wd;
        wd.emplace("watch_dir", BencodeValue{wf.watch_dir.string()});
        wd.emplace("category", BencodeValue{wf.category});
        wd.emplace("save_path", BencodeValue{wf.save_path.string()});
        wf_list.emplace_back(std::move(wd));
    }
    dict.emplace("watch_folders", BencodeValue{std::move(wf_list)});
    dict.emplace("alt_enabled", BencodeValue{std::int64_t{settings.alt_speed.enabled ? 1 : 0}});
    dict.emplace("alt_dl_limit",
                 BencodeValue{static_cast<std::int64_t>(settings.alt_speed.download_limit_bps)});
    dict.emplace("alt_ul_limit",
                 BencodeValue{static_cast<std::int64_t>(settings.alt_speed.upload_limit_bps)});
    dict.emplace("alt_sched_enabled",
                 BencodeValue{std::int64_t{settings.alt_speed.schedule_enabled ? 1 : 0}});
    dict.emplace("alt_sched_start",
                 BencodeValue{static_cast<std::int64_t>(settings.alt_speed.start_minute)});
    dict.emplace("alt_sched_end",
                 BencodeValue{static_cast<std::int64_t>(settings.alt_speed.end_minute)});
    dict.emplace("alt_sched_days",
                 BencodeValue{static_cast<std::int64_t>(settings.alt_speed.days)});
    dict.emplace("use_incomplete_dir",
                 BencodeValue{std::int64_t{settings.storage_staging.use_incomplete_dir ? 1 : 0}});
    dict.emplace("incomplete_dir", BencodeValue{settings.storage_staging.incomplete_dir.string()});
    dict.emplace(
        "append_incomplete_ext",
        BencodeValue{std::int64_t{settings.storage_staging.append_incomplete_ext ? 1 : 0}});
    dict.emplace("preallocate_files",
                 BencodeValue{std::int64_t{settings.storage_staging.preallocate_files ? 1 : 0}});
    dict.emplace("notify_complete",
                 BencodeValue{std::int64_t{settings.completion.notify_on_complete ? 1 : 0}});
    dict.emplace("run_ext_cmd",
                 BencodeValue{std::int64_t{settings.completion.run_external_command ? 1 : 0}});
    dict.emplace("ext_cmd_tmpl", BencodeValue{settings.completion.command_template});
    dict.emplace("theme_mode", BencodeValue{static_cast<std::int64_t>(settings.theme_mode)});
    dict.emplace("dark_theme", BencodeValue{std::int64_t{settings.dark_theme ? 1 : 0}});
    dict.emplace("close_to_tray", BencodeValue{std::int64_t{settings.close_to_tray ? 1 : 0}});
    dict.emplace("clipboard_magnet_watcher",
                 BencodeValue{std::int64_t{settings.clipboard_magnet_watcher}});
    dict.emplace("check_for_updates_on_startup",
                 BencodeValue{std::int64_t{settings.check_for_updates_on_startup}});
    dict.emplace("anonymous_mode", BencodeValue{std::int64_t{settings.anonymous_mode ? 1 : 0}});
    dict.emplace("prevent_sleep_dl",
                 BencodeValue{std::int64_t{settings.prevent_sleep_while_downloading ? 1 : 0}});
    dict.emplace("default_auto_tmm", BencodeValue{std::int64_t{settings.default_auto_tmm ? 1 : 0}});
    if (!settings.bind_interface.empty()) {
        dict.emplace("bind_interface", BencodeValue{settings.bind_interface});
    }
    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<SessionSettings> DecodeSettings(std::span<const std::byte> data,
                                       bool* secret_decrypt_failed) {
    if (secret_decrypt_failed != nullptr) {
        *secret_decrypt_failed = false;
    }
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Settings file is not a Bencode dictionary");
    }

    SessionSettings s;
    if (const auto it = dict->find("download_dir"); it != dict->end() && it->second.IsBytes()) {
        s.download_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("state_dir"); it != dict->end() && it->second.IsBytes()) {
        s.state_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("listen_port"); it != dict->end() && it->second.IsInt()) {
        s.listen_port =
            static_cast<std::uint16_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 65535));
    }
    if (const auto it = dict->find("max_conns_torrent"); it != dict->end() && it->second.IsInt()) {
        s.max_connections_per_torrent =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("max_conns_global"); it != dict->end() && it->second.IsInt()) {
        s.max_global_connections =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("dl_limit"); it != dict->end() && it->second.IsInt()) {
        s.download_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("ul_limit"); it != dict->end() && it->second.IsInt()) {
        s.upload_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("cache_bytes"); it != dict->end() && it->second.IsInt()) {
        s.disk_cache_bytes =
            static_cast<std::size_t>(std::max<std::int64_t>(1048576, *it->second.AsInt()));
    }
    if (const auto it = dict->find("encryption"); it != dict->end() && it->second.IsInt()) {
        const auto raw = std::clamp<std::int64_t>(*it->second.AsInt(), 0, 2);
        s.encryption = static_cast<EncryptionPolicy>(raw);
    }
    if (const auto it = dict->find("transport_mode"); it != dict->end() && it->second.IsInt()) {
        const auto raw = std::clamp<std::int64_t>(*it->second.AsInt(), 0, 2);
        s.transport_mode = static_cast<TransportMode>(raw);
    }
    if (const auto it = dict->find("proxy_enabled"); it != dict->end() && it->second.IsInt()) {
        s.proxy.enabled = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("proxy_type"); it != dict->end() && it->second.IsInt()) {
        s.proxy.type = (*it->second.AsInt() == 1) ? ProxyType::Http : ProxyType::Socks5;
    }
    if (const auto it = dict->find("proxy_host"); it != dict->end() && it->second.IsBytes()) {
        s.proxy.host = *it->second.AsBytes();
    }
    if (const auto it = dict->find("proxy_port"); it != dict->end() && it->second.IsInt()) {
        s.proxy.port =
            static_cast<std::uint16_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 1, 65535));
    }
    if (const auto it = dict->find("proxy_user"); it != dict->end() && it->second.IsBytes()) {
        s.proxy.username = *it->second.AsBytes();
    }
    if (const auto it = dict->find("proxy_pass_dpapi"); it != dict->end() && it->second.IsBytes()) {
        const auto& raw = *it->second.AsBytes();
        const auto bytes = std::as_bytes(std::span<const char>(raw.data(), raw.size()));
        if (auto dec = UnprotectUserSecret(bytes, "harbour.proxy_pass"); dec.has_value()) {
            s.proxy.password = std::move(*dec);
        } else {
            s.proxy.password.clear();
            if (secret_decrypt_failed != nullptr) {
                *secret_decrypt_failed = true;
            }
        }
    } else if (const auto legacy_it = dict->find("proxy_pass");
               legacy_it != dict->end() && legacy_it->second.IsBytes()) {
        s.proxy.password = *legacy_it->second.AsBytes();
    }
    if (const auto it = dict->find("proxy_leak_guard"); it != dict->end() && it->second.IsInt()) {
        s.proxy.strict_leak_guard = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("ip_filter_enabled"); it != dict->end() && it->second.IsInt()) {
        s.ip_filter.enabled = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("ip_filter_path"); it != dict->end() && it->second.IsBytes()) {
        s.ip_filter.file_path = *it->second.AsBytes();
    }
    if (const auto it = dict->find("ip_filter_trackers"); it != dict->end() && it->second.IsInt()) {
        s.ip_filter.filter_trackers = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_dht"); it != dict->end() && it->second.IsInt()) {
        s.enable_dht = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_pex"); it != dict->end() && it->second.IsInt()) {
        s.enable_pex = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_lsd"); it != dict->end() && it->second.IsInt()) {
        s.enable_lsd = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_port_mapping");
        it != dict->end() && it->second.IsInt()) {
        s.enable_port_mapping = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("seed_ratio_milli"); it != dict->end() && it->second.IsInt()) {
        s.seed_ratio_limit =
            static_cast<double>(std::max<std::int64_t>(0, *it->second.AsInt())) / 1000.0;
    }
    if (const auto it = dict->find("seed_time_limit_min");
        it != dict->end() && it->second.IsInt()) {
        s.seed_time_limit_minutes =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("pause_on_complete"); it != dict->end() && it->second.IsInt()) {
        s.pause_on_complete = *it->second.AsInt() == 1;
    }
    if (const auto it = dict->find("seed_limit_action");
        it != dict->end() && it->second.IsInt() && *it->second.AsInt() == 1) {
        s.seed_limit_action = SeedLimitAction::RemoveTorrent;
    }
    if (const auto it = dict->find("queue_enabled"); it != dict->end() && it->second.IsInt()) {
        s.queue.enabled = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("queue_max_dl"); it != dict->end() && it->second.IsInt()) {
        s.queue.max_active_downloads =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("queue_max_ul"); it != dict->end() && it->second.IsInt()) {
        s.queue.max_active_seeds =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("queue_max_total"); it != dict->end() && it->second.IsInt()) {
        s.queue.max_active_total =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("categories"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            const auto* cd = elem.AsDict();
            if (cd == nullptr) {
                continue;
            }
            const auto nit = cd->find("name");
            if (nit == cd->end() || !nit->second.IsBytes() || nit->second.AsBytes()->empty()) {
                continue;
            }
            CategoryConfig cat;
            cat.name = *nit->second.AsBytes();
            if (const auto pit = cd->find("save_path"); pit != cd->end() && pit->second.IsBytes()) {
                cat.save_path = *pit->second.AsBytes();
            }
            s.categories.push_back(std::move(cat));
        }
    }
    if (const auto it = dict->find("tags"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* str = elem.AsBytes(); str != nullptr && !str->empty()) {
                s.tags.push_back(*str);
            }
        }
    }
    if (const auto it = dict->find("banned_ips"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* str = elem.AsBytes(); str != nullptr && !str->empty()) {
                s.banned_ips.push_back(*str);
            }
        }
    }
    if (const auto it = dict->find("watch_folders"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            const auto* wd = elem.AsDict();
            if (wd == nullptr) {
                continue;
            }
            const auto wit = wd->find("watch_dir");
            if (wit == wd->end() || !wit->second.IsBytes() || wit->second.AsBytes()->empty()) {
                continue;
            }
            WatchFolderConfig wf;
            wf.watch_dir = *wit->second.AsBytes();
            if (const auto cit = wd->find("category"); cit != wd->end() && cit->second.IsBytes()) {
                wf.category = *cit->second.AsBytes();
            }
            if (const auto sit = wd->find("save_path"); sit != wd->end() && sit->second.IsBytes()) {
                wf.save_path = *sit->second.AsBytes();
            }
            s.watch_folders.push_back(std::move(wf));
        }
    }
    if (const auto it = dict->find("alt_enabled"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.enabled = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("alt_dl_limit"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.download_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("alt_ul_limit"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.upload_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("alt_sched_enabled"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.schedule_enabled = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("alt_sched_start"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.start_minute =
            static_cast<std::uint16_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 1439));
    }
    if (const auto it = dict->find("alt_sched_end"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.end_minute =
            static_cast<std::uint16_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 1439));
    }
    if (const auto it = dict->find("alt_sched_days"); it != dict->end() && it->second.IsInt()) {
        s.alt_speed.days =
            static_cast<ScheduleDays>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 2));
    }
    if (const auto it = dict->find("use_incomplete_dir"); it != dict->end() && it->second.IsInt()) {
        s.storage_staging.use_incomplete_dir = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("incomplete_dir"); it != dict->end() && it->second.IsBytes()) {
        s.storage_staging.incomplete_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("append_incomplete_ext");
        it != dict->end() && it->second.IsInt()) {
        s.storage_staging.append_incomplete_ext = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("preallocate_files"); it != dict->end() && it->second.IsInt()) {
        s.storage_staging.preallocate_files = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("notify_complete"); it != dict->end() && it->second.IsInt()) {
        s.completion.notify_on_complete = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("run_ext_cmd"); it != dict->end() && it->second.IsInt()) {
        s.completion.run_external_command = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("ext_cmd_tmpl"); it != dict->end() && it->second.IsBytes()) {
        s.completion.command_template = *it->second.AsBytes();
    }
    if (const auto it = dict->find("dark_theme"); it != dict->end() && it->second.IsInt()) {
        s.dark_theme = (*it->second.AsInt() != 0);
        s.theme_mode = s.dark_theme ? ThemeMode::Dark : ThemeMode::Light;
    }
    if (const auto it = dict->find("theme_mode"); it != dict->end() && it->second.IsInt()) {
        const auto raw = std::clamp<std::int64_t>(*it->second.AsInt(), 0, 2);
        s.theme_mode = static_cast<ThemeMode>(raw);
        if (s.theme_mode == ThemeMode::Dark) {
            s.dark_theme = true;
        } else if (s.theme_mode == ThemeMode::Light) {
            s.dark_theme = false;
        }
    }
    if (const auto it = dict->find("close_to_tray"); it != dict->end() && it->second.IsInt()) {
        s.close_to_tray = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("clipboard_magnet_watcher");
        it != dict->end() && it->second.IsInt()) {
        s.clipboard_magnet_watcher = *it->second.AsInt() == 1;
    }
    if (const auto it = dict->find("check_for_updates_on_startup");
        it != dict->end() && it->second.IsInt()) {
        s.check_for_updates_on_startup = *it->second.AsInt() == 1;
    }
    if (const auto it = dict->find("anonymous_mode"); it != dict->end() && it->second.IsInt()) {
        s.anonymous_mode = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("prevent_sleep_dl"); it != dict->end() && it->second.IsInt()) {
        s.prevent_sleep_while_downloading = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("default_auto_tmm"); it != dict->end() && it->second.IsInt()) {
        s.default_auto_tmm = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("bind_interface"); it != dict->end() && it->second.IsBytes()) {
        s.bind_interface = *it->second.AsBytes();
    }
    return s;
}

} // namespace harbour
