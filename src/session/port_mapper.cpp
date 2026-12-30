#include "session/port_mapper.hpp"

#include <chrono>
#include <format>
#include <string>

#include "core/rust_ffi.hpp"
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
    const auto response = std::span<const std::byte>(buf.data(), (*rec)->first);
    ffi::ScopedFfiBytes location;
    if (harbour_rs_upnp_ssdp_location(ffi::FfiByteView(response), &location.raw) != HARBOUR_FFI_OK ||
        location.raw.len == 0U) {
        return;
    }
    const auto desc_url = location.ToString();
    auto desc = HttpClient::Get(desc_url, std::chrono::milliseconds(1500));
    if (!desc) {
        return;
    }
    // The existing SOAP action is specifically for WANIPConnection:1.
    ffi::ScopedFfiBytes control;
    if (harbour_rs_upnp_wanip_v1_control_url(ffi::FfiByteView(desc->body), ffi::FfiByteView(desc_url),
                                            &control.raw) != HARBOUR_FFI_OK ||
        control.raw.len == 0U) {
        return;
    }
    const auto ctrl_url = control.ToString();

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
    (void)harbour_rs_natpmp_encode(internal_port, external_port, lifetime_sec, tcp,
                                   reinterpret_cast<std::uint8_t*>(pkt.data()));
    return pkt;
}

Result<NatPmpMapping> PortMapper::ParseNatPmpMapResponse(std::span<const std::byte> data) {
    HarbourNatPmpMapping out{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_natpmp_parse(ffi::FfiByteView(data), &out, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return NatPmpMapping{.internal_port = out.internal_port,
                         .external_port = out.external_port,
                         .lifetime_sec = out.lifetime_sec};
}

} // namespace harbour
