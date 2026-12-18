#include "session/rss_engine.hpp"
#include "session/search_engine.hpp"
#include "session/session.hpp"
#include "ui/layout/search_helpers.hpp"

#include <gtest/gtest.h>

namespace harbour {
namespace {
TEST(SearchHelpersTest, FiltersAndStablySortsWithoutChangingSnapshot) {
    std::vector<TorznabSearchResult> rows(3);
    rows[0].title = "Zebra";
    rows[0].indexer_name = "Alpha";
    rows[0].seeders = 1;
    rows[1].title = "alpha";
    rows[1].indexer_name = "Zulu";
    rows[1].seeders = 4;
    rows[2].title = "Example";
    rows[2].category = "Linux";
    rows[2].seeders = 4;
    rows[2].size_bytes = 1ULL << 34;
    using Order = std::vector<std::size_t>;
    using Sort = SearchSortColumn;
    EXPECT_EQ(FilterAndSortSearchResults(rows, ""), Order({1, 2, 0}));
    EXPECT_EQ(FilterAndSortSearchResults(rows, "LiNu"), Order({2}));
    EXPECT_EQ(FilterAndSortSearchResults(rows, "ALP", Sort::Title, true), Order({1, 0}));
    EXPECT_EQ(FilterAndSortSearchResults(rows, "alp", Sort::Indexer, true), Order({0, 1}));
    EXPECT_EQ(FilterAndSortSearchResults(rows, "", Sort::Size, false), Order({2, 0, 1}));
    EXPECT_EQ(FilterAndSortSearchResults(rows, "", Sort::Seeders, true), Order({0, 1, 2}));
    EXPECT_TRUE(FilterAndSortSearchResults(rows, "missing").empty());
    EXPECT_EQ(rows[0].title, "Zebra");
}

TEST(SearchHelpersTest, ConstructsPublicMagnetOnlyFromValidHashAndEncodedTitle) {
    TorznabSearchResult row;
    row.title = "A & B";
    row.download_url = "https://private/download?apikey=secret";
    row.magnet_url = "magnet:?xt=private&tr=secret";
    EXPECT_TRUE(BuildMagnetUriFromSearchResult(row).empty());
    row.info_hash.assign(40, 'A');
    EXPECT_EQ(BuildMagnetUriFromSearchResult(row),
              "magnet:?xt=urn:btih:" + std::string(40, 'a') + "&dn=A%20%26%20B");
    row.info_hash.assign(64, 'b');
    EXPECT_EQ(BuildMagnetUriFromSearchResult(row),
              "magnet:?xt=urn:btmh:1220" + row.info_hash + "&dn=A%20%26%20B");
    row.info_hash.front() = '&';
    EXPECT_TRUE(BuildMagnetUriFromSearchResult(row).empty());
    row.info_hash.assign(41, 'f');
    EXPECT_TRUE(BuildMagnetUriFromSearchResult(row).empty());
}

TEST(TorznabTest, ParsesFeedAndDecodesLinks) {
    auto rows = ParseTorznabFeed(R"(<?xml version="1.0"?><rss><channel><!-- <item> -->
    <item><title><![CDATA[A & B]]> &#x26; C</title><pubDate>Today</pubDate>
    <link>https://example/details</link><enclosure length='4294967297' url='https://example/file?a=1&amp;b=2'/>
    <torznab:attr value='45' name='seeders'/><torznab:attr name='peers' value='60'/>
    <torznab:attr name='category' value='2000'/><torznab:attr name='downloadvolumefactor' value='0'/>
    <torznab:attr name='magneturl' value='magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'/>
    </item><item><title>Second</title><torznab:attr name='size' value='100'/>
    <torznab:attr name='infohash' value='bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb'/>
    </item></channel></rss>)",
                                 "a", "Test");
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->size(), 2U);
    const auto& first = rows->front();
    EXPECT_EQ(first.title, "A & B & C");
    EXPECT_EQ(first.indexer_id, "a");
    EXPECT_EQ(first.indexer_name, "Test");
    EXPECT_EQ(first.download_url, "https://example/file?a=1&b=2");
    EXPECT_TRUE(first.magnet_url.starts_with("magnet:?"));
    EXPECT_EQ(first.published, "Today");
    EXPECT_EQ(first.size_bytes, 4294967297ULL);
    EXPECT_EQ(first.seeders, 45U);
    EXPECT_EQ(first.peers, 60U);
    EXPECT_EQ(first.category, "2000");
    EXPECT_DOUBLE_EQ(first.download_volume_factor, 0.0);
    EXPECT_EQ(rows->back().size_bytes, 100U);
    EXPECT_EQ(rows->back().info_hash, std::string(40, 'b'));
}

TEST(TorznabTest, ParsesCapabilitiesAndSubcategories) {
    auto cats = ParseTorznabCaps(R"(<caps><categories><category id='2000' name='Movies &amp; TV'>
        <subcat id='2040' name='HD'/></category></categories></caps>)");
    ASSERT_TRUE(cats);
    ASSERT_EQ(cats->size(), 2U);
    EXPECT_EQ(cats->front().name, "Movies & TV");
    EXPECT_EQ(cats->back().id, 2040U);
}

TEST(TorznabTest, RejectsInvalidResponses) {
    for (auto xml : {"", "<error code='100'/>", "<rss><channel><item></channel></rss>",
                     "<rss><channel><item a='></item></channel></rss>", "<rss><channel/>",
                     "<!DOCTYPE rss><rss><channel/></rss>", "<rss><channel/></rss>extra"}) {
        EXPECT_FALSE(ParseTorznabFeed(xml, "a", "Test")) << xml;
    }
    EXPECT_FALSE(ParseTorznabCaps("<caps><categories></caps>"));
    EXPECT_FALSE(ParseTorznabCaps("<error/>"));
    EXPECT_TRUE(ParseTorznabFeed("<rss><channel/></rss>", "a", "Test"));
}

TEST(TorznabTest, DeduplicatesV1AndV2AndRetainsFallbackLinks) {
    TorznabSearchResult first, second, third, fourth;
    first.info_hash = std::string(40, 'A');
    first.seeders = 5;
    first.download_url = "https://example/download";
    second.magnet_url = "magnet:?xt=urn:btih:" + std::string(40, 'a');
    second.seeders = 15;
    third.magnet_url = "magnet:?xt=urn:btmh:1220" + std::string(64, 'b');
    fourth.info_hash = std::string(64, 'B');
    auto rows = DeduplicateSearchResults({first, second, third, fourth, {}, {}});
    ASSERT_EQ(rows.size(), 4U);
    EXPECT_EQ(rows.front().seeders, 15U);
    EXPECT_EQ(rows.front().download_url, first.download_url);
    EXPECT_EQ(rows.front().magnet_url, second.magnet_url);
    EXPECT_EQ(rows.front().info_hash, std::string(40, 'a'));
}

TEST(TorznabTest, IndexerStateRoundTrip) {
    TorznabIndexerConfig cfg{
        "abc", "Example", "https://example/api", "secret", false, {{123, "Video"}}, "OK"};
    auto decoded = DecodeSearchIndexers(EncodeSearchIndexers({cfg}));
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded->size(), 1U);
    const auto& result = decoded->front();
    EXPECT_EQ(result.id, cfg.id);
    EXPECT_EQ(result.api_key, cfg.api_key);
    EXPECT_TRUE(result.has_api_key);
    EXPECT_FALSE(result.enabled);
    EXPECT_EQ(result.last_status, cfg.last_status);
    ASSERT_EQ(result.categories.size(), 1U);
    EXPECT_EQ(result.categories.front().name, "Video");
    EXPECT_FALSE(DecodeSearchIndexers({}));
}

TEST(TorznabTest, MasksKeysAndRetainsThemDuringEdits) {
    Session session;
    SearchEngine engine(session);
    engine.Start({});
    TorznabIndexerConfig cfg;
    cfg.url = "https://example/api";
    cfg.name = "Example";
    cfg.api_key = "secret";
    cfg.enabled = false;
    engine.UpsertSearchIndexer(cfg);
    auto snapshot = engine.Snapshot();
    ASSERT_EQ(snapshot.indexers.size(), 1U);
    cfg = snapshot.indexers.front();
    EXPECT_TRUE(cfg.api_key.empty());
    EXPECT_FALSE(cfg.id.empty());
    cfg.name = "Edited";
    engine.UpsertSearchIndexer(cfg);
    engine.StartTorznabSearch("test", "", {});
    snapshot = engine.Snapshot();
    EXPECT_FALSE(snapshot.searching);
    ASSERT_EQ(snapshot.indexers.size(), 1U);
    EXPECT_TRUE(snapshot.indexers.front().has_api_key);
    engine.ClearTorznabSearch();
    EXPECT_TRUE(engine.Snapshot().active_query.empty());
    engine.RemoveSearchIndexer(cfg.id);
    EXPECT_TRUE(engine.Snapshot().indexers.empty());
    engine.Stop();
}

TEST(TorznabTest, EncryptsApiKeyAtRestAndRecoversOnCorruptedDpapi) {
    TorznabIndexerConfig cfg;
    cfg.id = "idx1";
    cfg.name = "MyIndexer";
    cfg.url = "https://idx.example/api";
    cfg.api_key = "super-secret-api-key";
    cfg.enabled = true;

    const auto encoded = EncodeSearchIndexers(std::vector<TorznabIndexerConfig>{cfg});
    const std::string_view wire(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    EXPECT_EQ(wire.find("super-secret-api-key"), std::string_view::npos);
    EXPECT_NE(wire.find("api_key_dpapi"), std::string_view::npos);

    std::size_t failed = 99U;
    const auto decoded = DecodeSearchIndexers(encoded, &failed);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(failed, 0U);
    ASSERT_EQ(decoded->size(), 1U);
    EXPECT_EQ(decoded->front().api_key, "super-secret-api-key");
    EXPECT_TRUE(decoded->front().has_api_key);

    constexpr std::string_view legacy =
        "ld7:api_key9:legacykey10:categoriesle7:enabledi1e2:id4:idx111:last_status0:4:name4:Test3:"
        "url18:https://a.test/apiee";
    std::size_t legacy_failed = 99U;
    const auto legacy_dec = DecodeSearchIndexers(std::as_bytes(std::span(legacy)), &legacy_failed);
    ASSERT_TRUE(legacy_dec.has_value());
    EXPECT_EQ(legacy_failed, 0U);
    EXPECT_EQ(legacy_dec->front().api_key, "legacykey");

    constexpr std::string_view bad_dpapi = "ld13:api_key_dpapi4:xxxx10:categoriesle7:enabledi1e2:"
                                           "id4:idx111:last_status0:4:name4:Test3:"
                                           "url18:https://a.test/apiee";
    std::size_t bad_failed = 0U;
    const auto bad_dec = DecodeSearchIndexers(std::as_bytes(std::span(bad_dpapi)), &bad_failed);
    ASSERT_TRUE(bad_dec.has_value());
    EXPECT_EQ(bad_failed, 1U);
    ASSERT_EQ(bad_dec->size(), 1U);
    EXPECT_EQ(bad_dec->front().name, "Test");
    EXPECT_TRUE(bad_dec->front().api_key.empty());
    EXPECT_FALSE(bad_dec->front().has_api_key);
}

TEST(SearchHelpersTest, MaintainsMruHistoryAndBuildsBatchMagnetList) {
    std::vector<std::string> history;
    PushSearchHistory(history, "  ubuntu  ", 3U);
    PushSearchHistory(history, "debian", 3U);
    PushSearchHistory(history, "arch", 3U);
    PushSearchHistory(history, "UBUNTU", 3U);
    ASSERT_EQ(history.size(), 3U);
    EXPECT_EQ(history[0], "UBUNTU");
    EXPECT_EQ(history[1], "arch");
    EXPECT_EQ(history[2], "debian");
    PushSearchHistory(history, "fedora", 3U);
    ASSERT_EQ(history.size(), 3U);
    EXPECT_EQ(history[0], "fedora");
    EXPECT_EQ(history[2], "arch");

    std::array<TorznabSearchResult, 2> results{};
    results[0].title = "Alpha ISO";
    results[0].info_hash = std::string(40, 'a');
    results[1].title = "Beta ISO";
    results[1].info_hash = std::string(40, 'b');
    const std::array<std::size_t, 2> sel{0U, 1U};
    const std::string joined = BuildMagnetListFromSearchResults(results, sel);
    EXPECT_NE(joined.find("btih:" + std::string(40, 'a')), std::string::npos);
    EXPECT_NE(joined.find('\n'), std::string::npos);
    EXPECT_NE(joined.find("btih:" + std::string(40, 'b')), std::string::npos);
}

TEST(RssRulePreviewTest, EvaluatesDraftRulesAndReportsRegexErrors) {
    std::array<RssFeedSnapshot, 2> feeds{};
    feeds[0].url = "https://a.test/rss";
    feeds[0].name = "FeedA";
    RssArticle a1;
    a1.guid = "1";
    a1.title = "Ubuntu 24.04 LTS x64";
    a1.torrent_url = "https://a.test/1.torrent";
    RssArticle a2;
    a2.guid = "2";
    a2.title = "Ubuntu 24.04 Beta";
    a2.torrent_url = "https://a.test/2.torrent";
    feeds[0].articles = {a1, a2};

    feeds[1].url = "https://b.test/rss";
    feeds[1].name = "FeedB";
    RssArticle a3;
    a3.guid = "3";
    a3.title = "Ubuntu Server ARM";
    a3.torrent_url = "https://b.test/3.torrent";
    feeds[1].articles = {a3};

    RssRule draft;
    draft.enabled = false;
    draft.must_contain = "ubuntu";
    draft.must_not_contain = "beta";
    const auto all_res = EvaluateRssRulePreview(draft, feeds);
    EXPECT_TRUE(all_res.regex_error.empty());
    EXPECT_EQ(all_res.total_evaluated, 3U);
    ASSERT_EQ(all_res.matches.size(), 2U);
    EXPECT_EQ(all_res.matches[0].feed_name, "FeedA");
    EXPECT_EQ(all_res.matches[1].feed_name, "FeedB");

    draft.feed_url = "https://a.test/rss";
    const auto scoped = EvaluateRssRulePreview(draft, feeds);
    EXPECT_EQ(scoped.total_evaluated, 2U);
    ASSERT_EQ(scoped.matches.size(), 1U);

    draft.use_regex = true;
    draft.must_contain = "[unclosed";
    const auto bad_rx = EvaluateRssRulePreview(draft, feeds);
    EXPECT_FALSE(bad_rx.regex_error.empty());
    EXPECT_TRUE(bad_rx.matches.empty());
}
} // namespace
} // namespace harbour
