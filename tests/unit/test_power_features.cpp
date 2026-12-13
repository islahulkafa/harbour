#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "bencode/bencode.hpp"
#include "session/rss_engine.hpp"
#include "session/session.hpp"
#include "session/session_log.hpp"
#include "session/session_stats.hpp"
#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "storage/piece_mapper.hpp"
#include "swarm/piece_picker.hpp"
#include "swarm/super_seeder.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

harbour::TorrentMeta MakeSingleFileMeta(std::uint32_t piece_count, std::uint32_t piece_len) {
    const std::uint64_t total = static_cast<std::uint64_t>(piece_count) * piece_len;
    std::string hashes(piece_count * 20U, 'a');
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("video.mkv")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(total)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_len)});
    info.emplace("pieces", harbour::BencodeValue{std::move(hashes)});
    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::ParseTorrentBytes(
               harbour::EncodeBencode(harbour::BencodeValue{std::move(root)}))
        .value();
}

harbour::DiskRenameFileResult WaitRenameCompletion(harbour::DiskManager& disk) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        auto completions = disk.PopCompletions();
        for (auto& c : completions) {
            if (auto* r = std::get_if<harbour::DiskRenameFileResult>(&c)) {
                return *r;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return harbour::DiskRenameFileResult{
        0,
        0,
        {},
        harbour::MakeError(harbour::ErrorCode::Timeout, "Timed out waiting for rename").error()};
}

} // namespace

TEST(PiecePickerTest, FirstAndLastPiecePriorityPicksBoundaryPiecesFirst) {
    const auto meta = MakeSingleFileMeta(6, 16384);
    std::vector<bool> have(6, false);
    std::vector<harbour::FilePriority> prios{harbour::FilePriority::Normal};

    harbour::PiecePicker picker(meta, have, prios);
    picker.SetFirstLastPiecePriority(true);

    // Peer has all pieces; without edge priority availability is uniform [1,1,1,1,1,1].
    const std::vector<bool> peer_bf(6, true);
    picker.AddPeerBitfield(peer_bf);

    const auto pick1 = picker.PickNextBlocks(1, peer_bf, 1);
    ASSERT_EQ(pick1.size(), 1U);
    EXPECT_TRUE(pick1[0].piece == 0U || pick1[0].piece == 5U);
    const std::uint32_t first_picked = pick1[0].piece;

    const auto pick2 = picker.PickNextBlocks(2, peer_bf, 1);
    ASSERT_EQ(pick2.size(), 1U);
    EXPECT_EQ(pick2[0].piece, first_picked == 0U ? 5U : 0U);
}

TEST(SuperSeederTest, OffersOneRarePiecePerPeerAndUnlocksOnRedistribution) {
    harbour::SuperSeeder ss(4);
    const std::vector<bool> empty_bf(4, false);
    const auto t0 = std::chrono::steady_clock::now();

    ss.OnPeerConnected(10);
    ss.OnPeerConnected(20);

    const auto offer1 = ss.PickOfferForPeer(10, empty_bf, t0);
    ASSERT_TRUE(offer1.has_value());
    EXPECT_TRUE(ss.IsPieceAllowedForPeer(10, *offer1));
    EXPECT_FALSE(ss.IsPieceAllowedForPeer(10, (*offer1 + 1U) % 4U));

    // Peer 20 should get a different piece because offer1 is already in flight.
    const auto offer2 = ss.PickOfferForPeer(20, empty_bf, t0);
    ASSERT_TRUE(offer2.has_value());
    EXPECT_NE(*offer2, *offer1);

    // While offer1 is not yet redistributed, peer 10 cannot get a second offer.
    EXPECT_FALSE(ss.PickOfferForPeer(10, empty_bf, t0).has_value());

    // Peer 20 reports HAVE for offer1 (redistributed in swarm) -> peer 10 unlocks!
    ss.OnPeerHave(20, *offer1);
    std::vector<bool> peer10_bf(4, false);
    peer10_bf[*offer1] = true;
    const auto offer1_next = ss.PickOfferForPeer(10, peer10_bf, t0);
    ASSERT_TRUE(offer1_next.has_value());
    EXPECT_NE(*offer1_next, *offer1);
    EXPECT_NE(*offer1_next, *offer2);
}

TEST(SuperSeederTest, ExpiresStalledOfferAfterTimeout) {
    harbour::SuperSeeder ss(3);
    const std::vector<bool> empty_bf(3, false);
    ss.OnPeerConnected(1);

    const auto t0 = std::chrono::steady_clock::now();
    const auto offer = ss.PickOfferForPeer(1, empty_bf, t0, std::chrono::seconds(60));
    ASSERT_TRUE(offer.has_value());
    EXPECT_FALSE(
        ss.PickOfferForPeer(1, empty_bf, t0 + std::chrono::seconds(10), std::chrono::seconds(60))
            .has_value());

    // After 61s stalled offer expires and peer can receive an offer again.
    const auto reoffer =
        ss.PickOfferForPeer(1, empty_bf, t0 + std::chrono::seconds(61), std::chrono::seconds(60));
    ASSERT_TRUE(reoffer.has_value());
}

TEST(TorrentExportTest, ExportsV1AndHybridTorrentsPreservingExactInfoHashes) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_export_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const auto payload_path = root / "sample.bin";
    {
        std::ofstream out(payload_path, std::ios::binary);
        std::string data(40000U, 'Z');
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    harbour::TorrentCreateOptions opts;
    opts.source_path = payload_path;
    opts.version = harbour::TorrentVersion::Hybrid;
    opts.piece_length = 16384U;
    opts.tracker_tiers = {{"http://tracker.one/announce"}, {"http://tracker.two/announce"}};
    opts.web_seeds = {"http://cdn.example.com/sample.bin"};
    opts.comment = "milestone 19 test";

    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value()) << torrent_bytes.error().message;

    auto parsed = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;

    auto exported = harbour::ExportTorrentBytes(*parsed);
    ASSERT_TRUE(exported.has_value()) << exported.error().message;

    auto reparsed = harbour::ParseTorrentBytes(*exported);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;

    EXPECT_EQ(reparsed->info_hash_v1, parsed->info_hash_v1);
    EXPECT_EQ(reparsed->info_hash_v2, parsed->info_hash_v2);
    EXPECT_EQ(reparsed->raw_info_bytes, parsed->raw_info_bytes);
    EXPECT_EQ(reparsed->tracker_tiers.size(), 2U);
    EXPECT_EQ(reparsed->web_seeds, parsed->web_seeds);
    EXPECT_EQ(reparsed->piece_layers.size(), parsed->piece_layers.size());

    std::filesystem::remove_all(root);
}

TEST(ResumeDataTest, RoundTripsSuperSeedingFirstLastAndFileRenames) {
    harbour::ResumeData in;
    in.info_hash.fill(std::byte{0x42});
    in.name = "Renamed Release";
    in.save_path = "C:/Downloads";
    in.have_pieces = {true, false, true};
    in.first_last_piece_priority = true;
    in.super_seeding = true;
    in.file_path_overrides[0] = "renamed/part1.mkv";
    in.file_path_overrides[2] = "sub/extra.srt";

    const auto encoded = harbour::EncodeResumeData(in);
    const auto decoded = harbour::DecodeResumeData(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(decoded->name, "Renamed Release");
    EXPECT_TRUE(decoded->first_last_piece_priority);
    EXPECT_TRUE(decoded->super_seeding);
    ASSERT_EQ(decoded->file_path_overrides.size(), 2U);
    EXPECT_EQ(decoded->file_path_overrides.at(0), "renamed/part1.mkv");
    EXPECT_EQ(decoded->file_path_overrides.at(2), "sub/extra.srt");
}

TEST(DiskRenameTest, RenamesFileOnDiskAndRejectsTraversal) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_disk_rename_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    EXPECT_FALSE(harbour::ValidateSafeRelativePath("").has_value());
    EXPECT_FALSE(harbour::ValidateSafeRelativePath("../escape.bin").has_value());
    EXPECT_FALSE(harbour::ValidateSafeRelativePath("C:/abs/file.bin").has_value());
    EXPECT_EQ(harbour::ValidateSafeRelativePath("dir\\sub/file.bin").value(), "dir/sub/file.bin");

    const auto payload_path = root / "orig.bin";
    {
        std::ofstream out(payload_path, std::ios::binary);
        std::string data(16384U, 'Q');
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    harbour::TorrentCreateOptions opts;
    opts.source_path = payload_path;
    opts.version = harbour::TorrentVersion::V1;
    opts.piece_length = 16384U;
    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes).value();

    harbour::DiskManager disk(1, 1024U * 1024U, []() {});
    ASSERT_TRUE(disk.RegisterTorrent(1, meta, root, {harbour::FilePriority::Normal}).has_value());

    // Reject path traversal
    disk.AsyncRenameFile(1, 0, "../evil.bin");
    const auto bad = WaitRenameCompletion(disk);
    EXPECT_TRUE(bad.error.has_value());

    // Valid rename moves orig.bin -> nested/moved.bin
    disk.AsyncRenameFile(1, 0, "nested/moved.bin");
    const auto good = WaitRenameCompletion(disk);
    ASSERT_FALSE(good.error.has_value()) << good.error->message;
    EXPECT_EQ(good.new_relative_path.generic_string(), "nested/moved.bin");
    EXPECT_FALSE(std::filesystem::exists(payload_path));
    EXPECT_TRUE(std::filesystem::exists(root / "nested" / "moved.bin"));

    disk.UnregisterTorrent(1);
    std::filesystem::remove_all(root);
}

TEST(SessionLogTest, RingBufferEvictsOldestAndTracksGeneration) {
    harbour::SessionLog log(4);
    const std::uint64_t initial_gen = log.Generation();

    for (int i = 1; i <= 6; ++i) {
        log.Append(harbour::LogLevel::Info, harbour::LogCategory::Session,
                   "msg-" + std::to_string(i));
    }

    EXPECT_EQ(log.Generation(), initial_gen + 6U);
    const auto entries = log.Entries();
    ASSERT_EQ(entries.size(), 4U);
    EXPECT_EQ(entries[0].seq, 3U);
    EXPECT_EQ(entries[0].message, "msg-3");
    EXPECT_EQ(entries[3].seq, 6U);
    EXPECT_EQ(entries[3].message, "msg-6");

    log.Clear();
    EXPECT_TRUE(log.Entries().empty());
    EXPECT_EQ(log.Generation(), initial_gen + 7U);

    log.Append(harbour::LogLevel::Warning, harbour::LogCategory::Tracker, "after-clear");
    const auto after = log.Entries();
    ASSERT_EQ(after.size(), 1U);
    EXPECT_EQ(after[0].seq, 7U);
    EXPECT_EQ(after[0].level, harbour::LogLevel::Warning);
    EXPECT_EQ(after[0].category, harbour::LogCategory::Tracker);
}

TEST(PowerSettingsTest, RoundTripsBindInterfaceSetting) {
    harbour::SessionSettings in;
    in.bind_interface = "WireGuard Tunnel";
    const auto encoded = harbour::EncodeSettings(in);
    const auto decoded = harbour::DecodeSettings(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(decoded->bind_interface, "WireGuard Tunnel");

    // Empty bind_interface remains backward-compatible
    harbour::SessionSettings def_in;
    const auto def_dec = harbour::DecodeSettings(harbour::EncodeSettings(def_in));
    ASSERT_TRUE(def_dec.has_value());
    EXPECT_TRUE(def_dec->bind_interface.empty());
}

TEST(PowerStatsTest, LifetimeStatsRoundTrip) {
    harbour::LifetimeStats in;
    in.all_time_downloaded_bytes = 1234567890ULL;
    in.all_time_uploaded_bytes = 987654321ULL;
    in.all_time_wasted_bytes = 32768ULL;
    in.all_time_hashfail_bytes = 262144ULL;
    in.all_time_hashfail_count = 1ULL;
    in.session_count = 7ULL;

    const auto encoded = harbour::EncodeLifetimeStats(in);
    const auto decoded = harbour::DecodeLifetimeStats(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(*decoded, in);
}

TEST(PowerSettingsTest, RoundTripsPowerAndAutoTmmSettingsAndResumeData) {
    harbour::SessionSettings in;
    in.prevent_sleep_while_downloading = false;
    in.default_auto_tmm = false;
    const auto decoded = harbour::DecodeSettings(harbour::EncodeSettings(in));
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_FALSE(decoded->prevent_sleep_while_downloading);
    EXPECT_FALSE(decoded->default_auto_tmm);

    // Defaults remain true when optional keys are absent
    const auto empty_dec = harbour::DecodeSettings(
        harbour::EncodeBencode(harbour::BencodeValue{harbour::BencodeDict{}}));
    ASSERT_TRUE(empty_dec.has_value());
    EXPECT_TRUE(empty_dec->prevent_sleep_while_downloading);
    EXPECT_TRUE(empty_dec->default_auto_tmm);

    harbour::ResumeData r_in;
    r_in.info_hash.fill(std::byte{0x42});
    r_in.name = "tmm.bin";
    r_in.save_path = "D:/Downloads/Movies";
    r_in.have_pieces = {true, false};
    r_in.auto_tmm = true;
    const auto r_dec = harbour::DecodeResumeData(harbour::EncodeResumeData(r_in));
    ASSERT_TRUE(r_dec.has_value()) << r_dec.error().message;
    EXPECT_TRUE(r_dec->auto_tmm);
}

TEST(RssEngineTest, ParsesRss2AndAtomWithCdataAndEntities) {
    const std::string rss2 = R"(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0">
  <channel>
    <title>Linux &amp; BSD Releases</title>
    <item>
      <title><![CDATA[Ubuntu 24.04 &amp; Extras S01E02]]></title>
      <guid>ep-102</guid>
      <pubDate>Mon, 01 Jan 2024 12:00:00 GMT</pubDate>
      <enclosure url="https://mirror.example.com/ubuntu-24.04.torrent" length="4194304" type="application/x-bittorrent" />
    </item>
    <item>
      <title>Debian 12 Magnet</title>
      <link>magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567</link>
    </item>
  </channel>
</rss>)";

    const auto parsed_rss = harbour::ParseRssFeedXml(rss2);
    ASSERT_TRUE(parsed_rss.has_value()) << parsed_rss.error().message;
    EXPECT_EQ(parsed_rss->title, "Linux & BSD Releases");
    ASSERT_EQ(parsed_rss->articles.size(), 2U);
    EXPECT_EQ(parsed_rss->articles[0].guid, "ep-102");
    EXPECT_EQ(parsed_rss->articles[0].title, "Ubuntu 24.04 &amp; Extras S01E02");
    EXPECT_EQ(parsed_rss->articles[0].torrent_url,
              "https://mirror.example.com/ubuntu-24.04.torrent");
    EXPECT_EQ(parsed_rss->articles[0].size_bytes, 4194304ULL);
    EXPECT_EQ(parsed_rss->articles[1].guid,
              "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567");
    EXPECT_EQ(parsed_rss->articles[1].torrent_url,
              "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567");

    const std::string atom = R"(<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>Atom Feed &lt;HD&gt;</title>
  <entry>
    <title>Arch ISO 2024.05.01</title>
    <id>urn:uuid:arch-20240501</id>
    <updated>2024-05-01T00:00:00Z</updated>
    <link rel="enclosure" type="application/x-bittorrent" href="https://arch.example.com/iso.torrent" length="1048576" />
  </entry>
</feed>)";

    const auto parsed_atom = harbour::ParseRssFeedXml(atom);
    ASSERT_TRUE(parsed_atom.has_value()) << parsed_atom.error().message;
    EXPECT_EQ(parsed_atom->title, "Atom Feed <HD>");
    ASSERT_EQ(parsed_atom->articles.size(), 1U);
    EXPECT_EQ(parsed_atom->articles[0].guid, "urn:uuid:arch-20240501");
    EXPECT_EQ(parsed_atom->articles[0].torrent_url, "https://arch.example.com/iso.torrent");
    EXPECT_EQ(parsed_atom->articles[0].size_bytes, 1048576ULL);
    EXPECT_EQ(parsed_atom->articles[0].published, "2024-05-01T00:00:00Z");
}

TEST(RssEngineTest, MatchesRulesRegexAndSmartEpisodeDeduplication) {
    EXPECT_EQ(harbour::ExtractEpisodeId("Show.Name.S02E14.1080p.WEB-DL"), "S02E14");
    EXPECT_EQ(harbour::ExtractEpisodeId("Another Show 3x07 HDTV"), "S03E07");
    EXPECT_EQ(harbour::ExtractEpisodeId("Daily.Show.2024-11-09.x264"), "2024-11-09");
    EXPECT_FALSE(harbour::ExtractEpisodeId("Generic Archive Pack").has_value());

    harbour::RssRule rule;
    rule.name = "Show HD";
    rule.enabled = true;
    rule.feed_url = "https://feed.example.com/rss";
    rule.must_contain = "Show.*1080p";
    rule.must_not_contain = "CAM|TS";
    rule.use_regex = true;
    rule.smart_episode_filter = true;

    harbour::RssArticle ep1_1080;
    ep1_1080.guid = "g1";
    ep1_1080.title = "Show Name S01E05 1080p";
    ep1_1080.torrent_url = "magnet:?xt=urn:btih:111";

    harbour::RssArticle ep1_cam;
    ep1_cam.guid = "g2";
    ep1_cam.title = "Show Name S01E05 1080p CAM";
    ep1_cam.torrent_url = "magnet:?xt=urn:btih:222";

    EXPECT_TRUE(harbour::MatchesRssRule(rule, rule.feed_url, ep1_1080));
    EXPECT_FALSE(harbour::MatchesRssRule(rule, rule.feed_url, ep1_cam));
    EXPECT_FALSE(harbour::MatchesRssRule(rule, "https://other.example.com/rss", ep1_1080));

    rule.downloaded_episodes.push_back("S01E05");
    harbour::RssArticle ep1_repack;
    ep1_repack.guid = "g3";
    ep1_repack.title = "Show.Name.S01E05.REPACK.1080p";
    ep1_repack.torrent_url = "magnet:?xt=urn:btih:333";
    EXPECT_FALSE(harbour::MatchesRssRule(rule, rule.feed_url, ep1_repack));
}

TEST(RssEngineTest, RoundTripsRssStatePersistence) {
    harbour::RssPersistedState state;
    harbour::RssFeedConfig feed;
    feed.url = "https://example.com/rss.xml";
    feed.name = "Example Feed";
    feed.refresh_minutes = 30;
    feed.enabled = true;
    feed.seen_guids = {"g1", "g2"};
    state.feeds.push_back(feed);

    harbour::RssRule rule;
    rule.name = "Ubuntu";
    rule.enabled = true;
    rule.feed_url = feed.url;
    rule.must_contain = "Ubuntu";
    rule.must_not_contain = "Beta";
    rule.use_regex = false;
    rule.smart_episode_filter = true;
    rule.category = "Linux";
    rule.save_path = "D:/ISO";
    rule.add_paused = true;
    rule.downloaded_episodes = {"2024-04-25"};
    state.rules.push_back(rule);

    const auto encoded = harbour::EncodeRssState(state);
    const auto decoded = harbour::DecodeRssState(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    ASSERT_EQ(decoded->feeds.size(), 1U);
    EXPECT_EQ(decoded->feeds[0].url, feed.url);
    EXPECT_EQ(decoded->feeds[0].name, "Example Feed");
    EXPECT_EQ(decoded->feeds[0].refresh_minutes, 30U);
    EXPECT_EQ(decoded->feeds[0].seen_guids, feed.seen_guids);

    ASSERT_EQ(decoded->rules.size(), 1U);
    EXPECT_EQ(decoded->rules[0].name, "Ubuntu");
    EXPECT_TRUE(decoded->rules[0].smart_episode_filter);
    EXPECT_TRUE(decoded->rules[0].add_paused);
    EXPECT_EQ(decoded->rules[0].category, "Linux");
    EXPECT_EQ(decoded->rules[0].save_path, "D:/ISO");
    EXPECT_EQ(decoded->rules[0].downloaded_episodes, rule.downloaded_episodes);
}

TEST(PowerStatsTest, DecodeHandlesCorruptNonDictAndNegativeValues) {
    EXPECT_FALSE(harbour::DecodeLifetimeStats({}).has_value());
    const std::string bad_bencode = "not-bencode";
    EXPECT_FALSE(harbour::DecodeLifetimeStats(std::as_bytes(std::span(bad_bencode))).has_value());

    const std::string non_dict = "i42e";
    EXPECT_FALSE(harbour::DecodeLifetimeStats(std::as_bytes(std::span(non_dict))).has_value());

    const std::string neg_and_partial = "d11:all_time_dli-50e13:session_counti3ee";
    const auto decoded =
        harbour::DecodeLifetimeStats(std::as_bytes(std::span(neg_and_partial)));
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(decoded->all_time_downloaded_bytes, 0ULL);
    EXPECT_EQ(decoded->all_time_uploaded_bytes, 0ULL);
    EXPECT_EQ(decoded->session_count, 3ULL);
}

TEST(RssEngineTest, RejectsMalformedXmlAndHandlesEmptyFeed) {
    EXPECT_FALSE(harbour::ParseRssFeedXml("").has_value());
    EXPECT_FALSE(harbour::ParseRssFeedXml("<html><body>not rss</body></html>").has_value());

    const std::string partial_rss = R"(<?xml version="1.0"?>
<rss version="2.0">
  <channel>
    <title>Test &quot;Feed&quot; &apos;A&apos; &#38; B</title>
    <item>
      <guid>empty-item</guid>
    </item>
    <item>
      <title>No URL Item</title>
      <guid>no-url</guid>
    </item>
    <item>
      <title>Valid Item</title>
      <link>magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567</link>
    </item>
  </channel>
</rss>)";
    const auto parsed = harbour::ParseRssFeedXml(partial_rss);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    EXPECT_EQ(parsed->title, "Test \"Feed\" 'A' & B");
    ASSERT_EQ(parsed->articles.size(), 2U);
    EXPECT_EQ(parsed->articles[0].title, "No URL Item");
    EXPECT_TRUE(parsed->articles[0].torrent_url.empty());
    EXPECT_EQ(parsed->articles[1].title, "Valid Item");
}

TEST(RssEngineTest, RuleMatchingEdgeCasesAndInvalidRegex) {
    harbour::RssArticle art;
    art.guid = "g1";
    art.title = "Fedora Workstation 41";
    art.torrent_url = "https://example.com/fedora.torrent";

    harbour::RssRule disabled_rule;
    disabled_rule.enabled = false;
    disabled_rule.must_contain = "Fedora";
    EXPECT_FALSE(
        harbour::MatchesRssRule(disabled_rule, "https://any.example.com/rss", art));

    harbour::RssRule any_feed_substr;
    any_feed_substr.enabled = true;
    any_feed_substr.feed_url = "";
    any_feed_substr.must_contain = "workstation";
    any_feed_substr.must_not_contain = "server";
    any_feed_substr.use_regex = false;
    EXPECT_TRUE(
        harbour::MatchesRssRule(any_feed_substr, "https://any.example.com/rss", art));

    any_feed_substr.must_not_contain = "FEDORA";
    EXPECT_FALSE(
        harbour::MatchesRssRule(any_feed_substr, "https://any.example.com/rss", art));

    harbour::RssRule bad_regex;
    bad_regex.enabled = true;
    bad_regex.use_regex = true;
    bad_regex.must_contain = "[unclosed";
    EXPECT_FALSE(harbour::MatchesRssRule(bad_regex, "https://any.example.com/rss", art));

    bad_regex.must_contain = "Fedora";
    bad_regex.must_not_contain = "[unclosed";
    EXPECT_FALSE(harbour::MatchesRssRule(bad_regex, "https://any.example.com/rss", art));

    const std::string non_dict = "li1ee";
    EXPECT_FALSE(harbour::DecodeRssState(std::as_bytes(std::span(non_dict))).has_value());
}

TEST(AutoTmmTest, ResolveAutoTmmPathEdgeCases) {
    const std::filesystem::path default_dir = "D:/Downloads";
    const std::vector<harbour::CategoryConfig> cats{
        {"Linux", "D:/ISO/Linux"},
        {"Nested", "D:/Media/TV/Shows"},
        {"NoPath", ""},
    };

    EXPECT_EQ(harbour::Session::ResolveAutoTmmPath("", cats, default_dir), default_dir);
    EXPECT_EQ(harbour::Session::ResolveAutoTmmPath("Unknown", cats, default_dir), default_dir);
    EXPECT_EQ(harbour::Session::ResolveAutoTmmPath("NoPath", cats, default_dir), default_dir);
    EXPECT_EQ(harbour::Session::ResolveAutoTmmPath("Linux", cats, default_dir),
              std::filesystem::path("D:/ISO/Linux"));
    EXPECT_EQ(harbour::Session::ResolveAutoTmmPath("Nested", cats, default_dir),
              std::filesystem::path("D:/Media/TV/Shows"));
}
