#include "session/search_engine.hpp"
#include "session/session.hpp"

#include <gtest/gtest.h>

namespace harbour {
namespace {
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
} // namespace
} // namespace harbour
