#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "api/http_server.hpp"
#include "api/json.hpp"
#include "api/web_api.hpp"
#include "session/settings.hpp"

namespace {

TEST(JsonTest, RoundTripPrimitivesArraysAndObjects) {
    harbour::JsonObject inner;
    inner["flag"] = true;
    inner["empty"] = nullptr;
    inner["count"] = std::int64_t{-42};
    inner["ratio"] = 1.5;
    inner["note"] = "line1\n\"quoted\"\t\\slash";

    harbour::JsonArray arr;
    arr.emplace_back(1);
    arr.emplace_back("two");
    arr.emplace_back(std::move(inner));

    harbour::JsonObject root;
    root["items"] = std::move(arr);

    const std::string encoded = harbour::SerializeJson(harbour::JsonValue(root));
    const auto decoded = harbour::ParseJson(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(*decoded, harbour::JsonValue(root));
}

TEST(JsonTest, DecodesUtf16SurrogatePairs) {
    const auto decoded = harbour::ParseJson("\"\\uD83D\\uDE00\"");
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    ASSERT_NE(decoded->AsString(), nullptr);
    EXPECT_EQ(*decoded->AsString(), "\xF0\x9F\x98\x80");
}

TEST(JsonTest, RejectsExcessiveDepthAndMalformedInput) {
    std::string deep(70, '[');
    deep.append(70, ']');
    EXPECT_FALSE(harbour::ParseJson(deep).has_value());
    EXPECT_FALSE(harbour::ParseJson("{\"a\": }").has_value());
    EXPECT_FALSE(harbour::ParseJson("[1, 2,]").has_value());
    EXPECT_FALSE(harbour::ParseJson("123 trailing").has_value());
}

TEST(HttpServerCodecTest, ParsesGetWithQueryAndLowercasesHeaders) {
    const std::string raw =
        "GET /api/v1/torrents?filter=active&q=ubuntu HTTP/1.1\r\n"
        "Host: 127.0.0.1:8080\r\n"
        "Authorization: Bearer secret123\r\n"
        "\r\n";
    std::size_t consumed = 0;
    const auto parsed = harbour::ParseHttpRequest(raw, consumed);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    ASSERT_TRUE(parsed->has_value());
    EXPECT_EQ(consumed, raw.size());
    EXPECT_EQ((*parsed)->method, "GET");
    EXPECT_EQ((*parsed)->path, "/api/v1/torrents");
    EXPECT_EQ((*parsed)->QueryParam("filter"), std::optional<std::string_view>("active"));
    EXPECT_EQ((*parsed)->QueryParam("q"), std::optional<std::string_view>("ubuntu"));
    EXPECT_EQ((*parsed)->Header("authorization"),
              std::optional<std::string_view>("Bearer secret123"));
}

TEST(HttpServerCodecTest, HandlesPartialStreamAndRejectsOversizedBody) {
    const std::string partial = "POST /api/v1/torrents HTTP/1.1\r\nContent-Length: 10\r\n\r\nabc";
    std::size_t consumed = 0;
    const auto res_partial = harbour::ParseHttpRequest(partial, consumed);
    ASSERT_TRUE(res_partial.has_value());
    EXPECT_FALSE(res_partial->has_value());
    EXPECT_EQ(consumed, 0U);

    const std::string too_big = "POST /api/v1/torrents HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n";
    EXPECT_FALSE(harbour::ParseHttpRequest(too_big, consumed, 1024U).has_value());
}

TEST(HttpServerCodecTest, ConstantTimeEqualAndSecurityHeaders) {
    EXPECT_TRUE(harbour::ConstantTimeEqual("abc123", "abc123"));
    EXPECT_FALSE(harbour::ConstantTimeEqual("abc123", "abc124"));
    EXPECT_FALSE(harbour::ConstantTimeEqual("abc123", "abc12"));

    harbour::HttpServerResponse resp;
    resp.status_code = 200;
    resp.status_text = "OK";
    resp.body = "{\"ok\":true}";
    const std::string wire = harbour::SerializeHttpResponse(resp, "/api/v1/health", true);
    EXPECT_NE(wire.find("X-Content-Type-Options: nosniff\r\n"), std::string::npos);
    EXPECT_NE(wire.find("X-Frame-Options: DENY\r\n"), std::string::npos);
    EXPECT_NE(wire.find("Cache-Control: no-store\r\n"), std::string::npos);
    EXPECT_NE(wire.find("Connection: close\r\n"), std::string::npos);
}

TEST(WebApiSettingsTest, RoundTripsThroughSessionSettingsCodec) {
    harbour::SessionSettings cfg;
    cfg.web_api.enabled = true;
    cfg.web_api.bind_host = "127.0.0.1";
    cfg.web_api.port = 9091;
    cfg.web_api.api_token = "tok_test_0123456789";

    const auto encoded = harbour::EncodeSettings(cfg);
    const auto decoded = harbour::DecodeSettings(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_TRUE(decoded->web_api.enabled);
    EXPECT_EQ(decoded->web_api.bind_host, "127.0.0.1");
    EXPECT_EQ(decoded->web_api.port, 9091U);
    EXPECT_EQ(decoded->web_api.api_token, "tok_test_0123456789");
}

TEST(WebApiTokenTest, GeneratesNonEmptyUniqueTokens) {
    const std::string t1 = harbour::GenerateRandomApiToken();
    const std::string t2 = harbour::GenerateRandomApiToken();
    EXPECT_EQ(t1.size(), 32U);
    EXPECT_EQ(t2.size(), 32U);
    EXPECT_NE(t1, t2);
}

} // namespace
