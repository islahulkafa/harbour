#include "session/port_mapper.hpp"

#include <chrono>
#include <format>
#include <string>

#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "tracker/http_client.hpp"

#ifdef _WIN32
#include <winsock2.h>

#include <iphlpapi.h>
#endif

namespace harbour {

namespace {

constexpr void WriteBe16(std::byte* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[1] = static_cast<std::byte>(v & 0xFFU);
}

constexpr void WriteBe32(std::byte* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    p[1] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    p[2] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[3] = static_cast<std::byte>(v & 0xFFU);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[0])) << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[1])));
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] std::optional<IpAddress> DefaultGatewayV4() {
#ifdef _WIN32
    ULONG size = 0;
    (void)GetAdaptersInfo(nullptr, &size);
    if (size == 0)
        return std::nullopt;
    std::vector<std::byte> buf(size);
    auto* info = reinterpret_cast<PIP_ADAPTER_INFO>(buf.data());
    if (GetAdaptersInfo(info, &size) != NO_ERROR) {
        return std::nullopt;
    }
    for (auto* cur = info; cur != nullptr; cur = cur->Next) {
        const std::string_view gw(cur->GatewayList.IpAddress.String);
        if (!gw.empty() && gw != "0.0.0.0") {
            if (auto ip = IpAddress::Parse(gw); ip.has_value()) {
                return *ip;
            }
        }
    }
#endif
    return std::nullopt;
}

void TryUpnpMap(std::uint16_t port, bool add) {
    auto sock = NativeSocket::CreateUdp(false);
    if (!sock || !sock->SetNonBlocking(true))
        return;

    const std::string msearch = "M-SEARCH * HTTP/1.1\r\n"
                                "HOST: 239.255.255.250:1900\r\n"
                                "MAN: \"ssdp:discover\"\r\n"
                                "MX: 1\r\n"
                                "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";

    const Endpoint ssdp_ep{IpAddress(IpAddress::V4Bytes{239, 255, 255, 250}), 1900};
    (void)sock->SendTo(std::as_bytes(std::span<const char>(msearch.data(), msearch.size())),
                       ssdp_ep);

    auto poller = Poller::Create();
    if (!poller || !poller->Add(sock->NativeHandle(), PollEvents::Read))
        return;
    auto ev = poller->Poll(std::chrono::milliseconds(800));
    if (!ev || ev->empty())
        return;

    std::array<std::byte, 2048> buf{};
    auto rec = sock->RecvFrom(buf);
    if (!rec || !rec->has_value())
        return;
    const std::string_view resp(reinterpret_cast<const char*>(buf.data()), (*rec)->first);
    const std::size_t loc_pos = resp.find("LOCATION:");
    const std::size_t loc_pos_ci =
        loc_pos == std::string_view::npos ? resp.find("Location:") : loc_pos;
    if (loc_pos_ci == std::string_view::npos)
        return;
    std::size_t start = loc_pos_ci + 9U;
    while (start < resp.size() && resp[start] == ' ')
        ++start;
    const std::size_t end = resp.find("\r\n", start);
    if (end == std::string_view::npos)
        return;
    const std::string desc_url(resp.substr(start, end - start));

    auto desc = HttpClient::Get(desc_url, std::chrono::milliseconds(1500));
    if (!desc)
        return;
    const std::string_view xml(reinterpret_cast<const char*>(desc->body.data()), desc->body.size());
    const std::size_t wan_pos = xml.find("WANIPConnection");
    if (wan_pos == std::string_view::npos)
        return;
    const std::size_t ctrl_pos = xml.find("<controlURL>", wan_pos);
    const std::size_t ctrl_end = xml.find("</controlURL>", ctrl_pos);
    if (ctrl_pos == std::string_view::npos || ctrl_end == std::string_view::npos)
        return;

    const std::string_view ctrl_path = xml.substr(ctrl_pos + 12U, ctrl_end - (ctrl_pos + 12U));
    const std::size_t scheme_end = desc_url.find("://");
    const std::size_t path_start = desc_url.find('/', scheme_end + 3U);
    const std::string base =
        path_start == std::string::npos ? desc_url : desc_url.substr(0, path_start);
    const std::string ctrl_url =
        ctrl_path.starts_with("http")
            ? std::string(ctrl_path)
            : (base + (ctrl_path.starts_with("/") ? "" : "/") + std::string(ctrl_path));

    const std::string action = add ? "AddPortMapping" : "DeletePortMapping";
    const std::string soap =
        add ? std::format("<?xml version=\"1.0\"?>"
                          "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                          "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
                          "<s:Body><u:AddPortMapping "
                          "xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
                          "<NewRemoteHost></NewRemoteHost><NewExternalPort>{}</NewExternalPort>"
                          "<NewProtocol>TCP</NewProtocol><NewInternalPort>{}</NewInternalPort>"
                          "<NewInternalClient></NewInternalClient><NewEnabled>1</NewEnabled>"
                          "<NewPortMappingDescription>Harbour</NewPortMappingDescription>"
                          "<NewLeaseDuration>3600</NewLeaseDuration>"
                          "</u:AddPortMapping></s:Body></s:Envelope>",
                          port, port)
            : std::format(
                  "<?xml version=\"1.0\"?>"
                  "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                  "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
                  "<s:Body><u:DeletePortMapping "
                  "xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
                  "<NewRemoteHost></NewRemoteHost><NewExternalPort>{}</NewExternalPort>"
                  "<NewProtocol>TCP</NewProtocol></u:DeletePortMapping></s:Body></s:Envelope>",
                  port);

    (void)HttpClient::Request(
        "POST", ctrl_url,
        {{"Content-Type", "text/xml; charset=\"utf-8\""},
         {"SOAPAction",
          std::format("\"urn:schemas-upnp-org:service:WANIPConnection:1#{}\"", action)}},
        std::as_bytes(std::span<const char>(soap.data(), soap.size())),
        std::chrono::milliseconds(1500));
}

} // namespace

PortMapper::PortMapper() : pool_(1U) {}
PortMapper::~PortMapper() noexcept {
    stop_requested_.store(true, std::memory_order_relaxed);
    pool_.Shutdown();
}

void PortMapper::MapPortAsync(std::uint16_t port) {
    if (port == 0U || stop_requested_.load(std::memory_order_relaxed))
        return;
    pool_.Enqueue([this, port] {
        if (stop_requested_.load(std::memory_order_relaxed))
            return;
        if (const auto gw = DefaultGatewayV4(); gw.has_value()) {
            if (auto sock = NativeSocket::CreateUdp(false); sock.has_value()) {
                const auto req_tcp = BuildNatPmpMapRequest(port, port, 3600U, true);
                const auto req_udp = BuildNatPmpMapRequest(port, port, 3600U, false);
                const Endpoint ep{*gw, 5351U};
                (void)sock->SendTo(req_tcp, ep);
                (void)sock->SendTo(req_udp, ep);
            }
        }
        if (!stop_requested_.load(std::memory_order_relaxed)) {
            TryUpnpMap(port, true);
        }
    });
}

void PortMapper::UnmapPortAsync(std::uint16_t port) {
    if (port == 0U)
        return;
    pool_.Enqueue([this, port] {
        if (const auto gw = DefaultGatewayV4(); gw.has_value()) {
            if (auto sock = NativeSocket::CreateUdp(false); sock.has_value()) {
                const auto req_tcp = BuildNatPmpMapRequest(port, port, 0U, true);
                const auto req_udp = BuildNatPmpMapRequest(port, port, 0U, false);
                const Endpoint ep{*gw, 5351U};
                (void)sock->SendTo(req_tcp, ep);
                (void)sock->SendTo(req_udp, ep);
            }
        }
        if (!stop_requested_.load(std::memory_order_relaxed)) {
            TryUpnpMap(port, false);
        }
    });
}

std::array<std::byte, 12> PortMapper::BuildNatPmpMapRequest(std::uint16_t internal_port,
                                                            std::uint16_t external_port,
                                                            std::uint32_t lifetime_sec,
                                                            bool tcp) noexcept {
    std::array<std::byte, 12> pkt{};
    pkt[0] = std::byte{0};
    pkt[1] = static_cast<std::byte>(tcp ? 2U : 1U);
    WriteBe16(pkt.data() + 4, internal_port);
    WriteBe16(pkt.data() + 6, external_port);
    WriteBe32(pkt.data() + 8, lifetime_sec);
    return pkt;
}

Result<NatPmpMapping> PortMapper::ParseNatPmpMapResponse(std::span<const std::byte> data) {
    if (data.size() < 16U) {
        return MakeError(ErrorCode::ParseError, "NAT-PMP response too short");
    }
    const std::uint16_t result_code = ReadBe16(data.data() + 2);
    if (result_code != 0U) {
        return MakeError(ErrorCode::NetworkError, std::format("NAT-PMP error {}", result_code));
    }
    return NatPmpMapping{.internal_port = ReadBe16(data.data() + 8),
                         .external_port = ReadBe16(data.data() + 10),
                         .lifetime_sec = ReadBe32(data.data() + 12)};
}

} // namespace harbour
