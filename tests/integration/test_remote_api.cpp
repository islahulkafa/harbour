#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "api/json.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"
#include "tracker/http_client.hpp"

namespace {

std::string BytesToString(std::span<const std::byte> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::span<const std::byte> StringToBytes(std::string_view s) {
    return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}

std::string Base64Encode(std::span<const std::byte> in) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2U) / 3U) * 4U);
    for (std::size_t i = 0; i < in.size(); i += 3U) {
        const auto b0 = static_cast<unsigned>(in[i]);
        const unsigned b1 = i + 1U < in.size() ? static_cast<unsigned>(in[i + 1U]) : 0U;
        const unsigned b2 = i + 2U < in.size() ? static_cast<unsigned>(in[i + 2U]) : 0U;
        const unsigned triple = (b0 << 16U) | (b1 << 8U) | b2;
        out.push_back(kTable[(triple >> 18U) & 0x3FU]);
        out.push_back(kTable[(triple >> 12U) & 0x3FU]);
        out.push_back(i + 1U < in.size() ? kTable[(triple >> 6U) & 0x3FU] : '=');
        out.push_back(i + 2U < in.size() ? kTable[triple & 0x3FU] : '=');
    }
    return out;
}

} // namespace

TEST(RemoteApiIntegrationTest, ServesHealthAuthCrudLimitsAndWebUi) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_remote_api_integ";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "dl");
    std::filesystem::create_directories(root / "state");

    const auto payload_path = root / "sample.bin";
    {
        std::ofstream out(payload_path, std::ios::binary);
        std::string chunk(32768U, 'H');
        out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    harbour::TorrentCreateOptions copts;
    copts.source_path = payload_path;
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 16384U;
    const auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value()) << torrent_bytes.error().message;

    harbour::SessionSettings cfg;
    cfg.download_dir = root / "dl";
    cfg.state_dir = root / "state";
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.web_api.enabled = true;
    cfg.web_api.bind_host = "127.0.0.1";
    cfg.web_api.port = 0;
    cfg.web_api.api_token = "integ_secret_token";

    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());
    const std::uint16_t port = session.WebApiPort();
    ASSERT_NE(port, 0U);

    const std::string base = std::format("http://127.0.0.1:{}", port);
    const std::vector<std::pair<std::string, std::string>> auth_headers = {
        {"Authorization", "Bearer integ_secret_token"},
        {"Content-Type", "application/json"},
    };

    const auto health = harbour::HttpClient::Get(base + "/api/v1/health");
    ASSERT_TRUE(health.has_value()) << health.error().message;
    EXPECT_EQ(health->status_code, 200);

    const auto unauth = harbour::HttpClient::Get(base + "/api/v1/status");
    ASSERT_TRUE(unauth.has_value());
    EXPECT_EQ(unauth->status_code, 401);

    const auto status = harbour::HttpClient::Request("GET", base + "/api/v1/status", auth_headers, {});
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(status->status_code, 200);
    const auto status_json = harbour::ParseJson(BytesToString(status->body));
    ASSERT_TRUE(status_json.has_value());
    ASSERT_NE(status_json->AsObject(), nullptr);

    harbour::JsonObject add_body;
    add_body["torrent_base64"] = Base64Encode(*torrent_bytes);
    const std::string add_payload = harbour::SerializeJson(harbour::JsonValue(std::move(add_body)));
    const auto added = harbour::HttpClient::Request("POST", base + "/api/v1/torrents", auth_headers,
                                                    StringToBytes(add_payload));
    ASSERT_TRUE(added.has_value()) << added.error().message;
    EXPECT_EQ(added->status_code, 201);
    const auto added_json = harbour::ParseJson(BytesToString(added->body));
    ASSERT_TRUE(added_json.has_value());
    const auto* added_obj = added_json->AsObject();
    ASSERT_NE(added_obj, nullptr);
    const auto ih_it = added_obj->find("id");
    ASSERT_NE(ih_it, added_obj->end());
    ASSERT_TRUE(ih_it->second.AsInt().has_value());
    const std::int64_t tid = *ih_it->second.AsInt();

    bool visible_in_snapshot = false;
    for (int attempt = 0; attempt < 50; ++attempt) {
        const auto get_t = harbour::HttpClient::Request(
            "GET", std::format("{}/api/v1/torrents/{}", base, tid), auth_headers, {});
        if (get_t.has_value() && get_t->status_code == 200) {
            visible_in_snapshot = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(visible_in_snapshot);

    const auto pause_resp = harbour::HttpClient::Request(
        "POST", std::format("{}/api/v1/torrents/{}/pause", base, tid), auth_headers, {});
    ASSERT_TRUE(pause_resp.has_value());
    EXPECT_EQ(pause_resp->status_code, 200);

    const auto resume_resp = harbour::HttpClient::Request(
        "POST", std::format("{}/api/v1/torrents/{}/resume", base, tid), auth_headers, {});
    ASSERT_TRUE(resume_resp.has_value());
    EXPECT_EQ(resume_resp->status_code, 200);

    const auto limits_resp = harbour::HttpClient::Request(
        "POST", base + "/api/v1/limits", auth_headers,
        StringToBytes("{\"download_limit_bps\":1048576,\"upload_limit_bps\":524288}"));
    ASSERT_TRUE(limits_resp.has_value());
    EXPECT_EQ(limits_resp->status_code, 200);

    const auto del_resp = harbour::HttpClient::Request(
        "DELETE", std::format("{}/api/v1/torrents/{}", base, tid), auth_headers, {});
    ASSERT_TRUE(del_resp.has_value());
    EXPECT_EQ(del_resp->status_code, 200);

    const auto ui_resp = harbour::HttpClient::Get(base + "/");
    ASSERT_TRUE(ui_resp.has_value());
    EXPECT_EQ(ui_resp->status_code, 200);
    EXPECT_NE(BytesToString(ui_resp->body).find("<!doctype html>"), std::string::npos);

    session.Stop();
    std::filesystem::remove_all(root);
}
