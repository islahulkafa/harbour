#include "platform/tls_stream.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <vector>

#ifdef _WIN32
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <schannel.h>
#include <security.h>
#endif

namespace harbour {

struct TlsClientStream::Impl {
    NativeSocket socket;
    std::wstring target_host_w;
    CredHandle cred_handle{};
    CtxtHandle ctxt_handle{};
    bool has_cred{false};
    bool has_ctxt{false};
    bool established{false};
    bool closed{false};
    SecPkgContext_StreamSizes stream_sizes{};
    std::vector<std::byte> enc_in;
    std::vector<std::byte> enc_out;
    std::vector<std::byte> dec_buf;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() noexcept {
        if (has_ctxt) {
            DeleteSecurityContext(&ctxt_handle);
        }
        if (has_cred) {
            FreeCredentialsHandle(&cred_handle);
        }
    }
};

TlsClientStream::~TlsClientStream() noexcept = default;
TlsClientStream::TlsClientStream(TlsClientStream&&) noexcept = default;
TlsClientStream& TlsClientStream::operator=(TlsClientStream&&) noexcept = default;

Result<TlsClientStream> TlsClientStream::Create(NativeSocket socket, std::string target_host) {
    auto impl = std::make_unique<Impl>();
    impl->socket = std::move(socket);

    const int wlen = MultiByteToWideChar(
        CP_UTF8, 0, target_host.data(), static_cast<int>(target_host.size()), nullptr, 0
    );
    if (wlen > 0) {
        impl->target_host_w.resize(static_cast<std::size_t>(wlen));
        MultiByteToWideChar(
            CP_UTF8,
            0,
            target_host.data(),
            static_cast<int>(target_host.size()),
            impl->target_host_w.data(),
            wlen
        );
    }

    SCHANNEL_CRED cred{};
    cred.dwVersion = SCHANNEL_CRED_VERSION;
    cred.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_AUTO_CRED_VALIDATION | SCH_USE_STRONG_CRYPTO;

    TimeStamp expiry{};
    wchar_t package_name[] = UNISP_NAME_W;
    const SECURITY_STATUS st = AcquireCredentialsHandleW(
        nullptr,
        package_name,
        SECPKG_CRED_OUTBOUND,
        nullptr,
        &cred,
        nullptr,
        nullptr,
        &impl->cred_handle,
        &expiry
    );
    if (st != SEC_E_OK) {
        return MakeError(
            ErrorCode::TlsError,
            std::format("AcquireCredentialsHandleW failed: 0x{:08x}", static_cast<unsigned long>(st))
        );
    }
    impl->has_cred = true;

    TlsClientStream stream;
    stream.impl_ = std::move(impl);
    return stream;
}

NativeSocketHandle TlsClientStream::NativeHandle() const noexcept {
    return impl_ ? impl_->socket.NativeHandle() : kInvalidSocket;
}

bool TlsClientStream::IsEstablished() const noexcept {
    return impl_ && impl_->established;
}

void TlsClientStream::Close() noexcept {
    if (impl_) {
        impl_->closed = true;
        impl_->socket.Close();
    }
}

Result<TlsStepStatus> TlsClientStream::StepHandshake() {
    if (!impl_) {
        return MakeError(ErrorCode::InvalidArgument, "Uninitialized TlsClientStream");
    }
    if (impl_->established) {
        return TlsStepStatus::Established;
    }

    while (!impl_->enc_out.empty()) {
        auto sent = impl_->socket.Send(impl_->enc_out);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->would_block) {
            return TlsStepStatus::WantWrite;
        }
        impl_->enc_out.erase(
            impl_->enc_out.begin(),
            impl_->enc_out.begin() + static_cast<std::ptrdiff_t>(sent->bytes)
        );
    }

    const DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                        ISC_REQ_CONFIDENTIALITY | ISC_RET_EXTENDED_ERROR |
                        ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;

    if (!impl_->has_ctxt) {
        SecBuffer out_buf{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc out_desc{SECBUFFER_VERSION, 1, &out_buf};
        DWORD out_flags = 0;
        TimeStamp expiry{};
        const SECURITY_STATUS st = InitializeSecurityContextW(
            &impl_->cred_handle,
            nullptr,
            impl_->target_host_w.empty() ? nullptr : impl_->target_host_w.data(),
            flags,
            0,
            SECURITY_NATIVE_DREP,
            nullptr,
            0,
            &impl_->ctxt_handle,
            &out_desc,
            &out_flags,
            &expiry
        );
        if (st != SEC_I_CONTINUE_NEEDED && st != SEC_E_OK) {
            return MakeError(
                ErrorCode::TlsError,
                std::format("Initial InitializeSecurityContextW failed: 0x{:08x}", static_cast<unsigned long>(st))
            );
        }
        impl_->has_ctxt = true;
        if (out_buf.cbBuffer > 0 && out_buf.pvBuffer != nullptr) {
            const auto* p = static_cast<const std::byte*>(out_buf.pvBuffer);
            impl_->enc_out.insert(impl_->enc_out.end(), p, p + out_buf.cbBuffer);
            FreeContextBuffer(out_buf.pvBuffer);
        }
        return StepHandshake();
    }

    std::array<std::byte, 16384> tmp{};
    auto rec = impl_->socket.Recv(tmp);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->closed && impl_->enc_in.empty()) {
        return MakeError(ErrorCode::TlsError, "TLS peer closed during handshake");
    }
    if (rec->bytes > 0) {
        impl_->enc_in.insert(
            impl_->enc_in.end(),
            tmp.begin(),
            tmp.begin() + static_cast<std::ptrdiff_t>(rec->bytes)
        );
    }
    if (impl_->enc_in.empty()) {
        return TlsStepStatus::WantRead;
    }

    std::array<SecBuffer, 2> in_bufs{
        SecBuffer{static_cast<unsigned long>(impl_->enc_in.size()), SECBUFFER_TOKEN, impl_->enc_in.data()},
        SecBuffer{0, SECBUFFER_EMPTY, nullptr}
    };
    SecBufferDesc in_desc{SECBUFFER_VERSION, 2, in_bufs.data()};
    SecBuffer out_buf{0, SECBUFFER_TOKEN, nullptr};
    SecBufferDesc out_desc{SECBUFFER_VERSION, 1, &out_buf};
    DWORD out_flags = 0;
    TimeStamp expiry{};

    const SECURITY_STATUS st = InitializeSecurityContextW(
        &impl_->cred_handle,
        &impl_->ctxt_handle,
        impl_->target_host_w.empty() ? nullptr : impl_->target_host_w.data(),
        flags,
        0,
        SECURITY_NATIVE_DREP,
        &in_desc,
        0,
        nullptr,
        &out_desc,
        &out_flags,
        &expiry
    );

    if (out_buf.cbBuffer > 0 && out_buf.pvBuffer != nullptr) {
        const auto* p = static_cast<const std::byte*>(out_buf.pvBuffer);
        impl_->enc_out.insert(impl_->enc_out.end(), p, p + out_buf.cbBuffer);
        FreeContextBuffer(out_buf.pvBuffer);
    }

    if (st == SEC_E_INCOMPLETE_MESSAGE) {
        return TlsStepStatus::WantRead;
    }

    if (in_bufs[1].BufferType == SECBUFFER_EXTRA && in_bufs[1].cbBuffer > 0) {
        const std::size_t extra = in_bufs[1].cbBuffer;
        const std::size_t consumed = impl_->enc_in.size() - extra;
        impl_->enc_in.erase(
            impl_->enc_in.begin(),
            impl_->enc_in.begin() + static_cast<std::ptrdiff_t>(consumed)
        );
    } else if (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) {
        impl_->enc_in.clear();
    }

    if (st == SEC_I_CONTINUE_NEEDED) {
        return StepHandshake();
    }
    if (st != SEC_E_OK) {
        return MakeError(
            ErrorCode::TlsError,
            std::format("TLS handshake failed: 0x{:08x}", static_cast<unsigned long>(st))
        );
    }

    const SECURITY_STATUS qst = QueryContextAttributesW(
        &impl_->ctxt_handle,
        SECPKG_ATTR_STREAM_SIZES,
        &impl_->stream_sizes
    );
    if (qst != SEC_E_OK) {
        return MakeError(ErrorCode::TlsError, "QueryContextAttributesW(STREAM_SIZES) failed");
    }

    impl_->established = true;
    while (!impl_->enc_out.empty()) {
        auto sent = impl_->socket.Send(impl_->enc_out);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->would_block) {
            return TlsStepStatus::WantWrite;
        }
        impl_->enc_out.erase(
            impl_->enc_out.begin(),
            impl_->enc_out.begin() + static_cast<std::ptrdiff_t>(sent->bytes)
        );
    }
    return TlsStepStatus::Established;
}

Result<IoTransfer> TlsClientStream::Send(std::span<const std::byte> plaintext) {
    if (!IsEstablished()) {
        return MakeError(ErrorCode::TlsError, "TLS stream not established");
    }
    while (!impl_->enc_out.empty()) {
        auto sent = impl_->socket.Send(impl_->enc_out);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->would_block) {
            return IoTransfer{.bytes = 0, .would_block = true, .closed = false};
        }
        impl_->enc_out.erase(
            impl_->enc_out.begin(),
            impl_->enc_out.begin() + static_cast<std::ptrdiff_t>(sent->bytes)
        );
    }
    if (plaintext.empty()) {
        return IoTransfer{};
    }

    const std::size_t chunk = std::min<std::size_t>(
        plaintext.size(),
        impl_->stream_sizes.cbMaximumMessage
    );
    std::vector<std::byte> packet(
        impl_->stream_sizes.cbHeader + chunk + impl_->stream_sizes.cbTrailer
    );
    std::memcpy(packet.data() + impl_->stream_sizes.cbHeader, plaintext.data(), chunk);

    std::array<SecBuffer, 4> bufs{
        SecBuffer{impl_->stream_sizes.cbHeader, SECBUFFER_STREAM_HEADER, packet.data()},
        SecBuffer{
            static_cast<unsigned long>(chunk),
            SECBUFFER_DATA,
            packet.data() + impl_->stream_sizes.cbHeader
        },
        SecBuffer{
            impl_->stream_sizes.cbTrailer,
            SECBUFFER_STREAM_TRAILER,
            packet.data() + impl_->stream_sizes.cbHeader + chunk
        },
        SecBuffer{0, SECBUFFER_EMPTY, nullptr}
    };
    SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs.data()};
    const SECURITY_STATUS st = EncryptMessage(&impl_->ctxt_handle, 0, &desc, 0);
    if (st != SEC_E_OK) {
        return MakeError(ErrorCode::TlsError, "EncryptMessage failed");
    }

    const std::size_t total_len = bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
    impl_->enc_out.insert(
        impl_->enc_out.end(),
        packet.begin(),
        packet.begin() + static_cast<std::ptrdiff_t>(total_len)
    );
    while (!impl_->enc_out.empty()) {
        auto sent = impl_->socket.Send(impl_->enc_out);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->would_block) {
            break;
        }
        impl_->enc_out.erase(
            impl_->enc_out.begin(),
            impl_->enc_out.begin() + static_cast<std::ptrdiff_t>(sent->bytes)
        );
    }
    return IoTransfer{.bytes = chunk, .would_block = false, .closed = false};
}

Result<IoTransfer> TlsClientStream::Recv(std::span<std::byte> plaintext_out) {
    if (!IsEstablished()) {
        return MakeError(ErrorCode::TlsError, "TLS stream not established");
    }

    if (!impl_->dec_buf.empty()) {
        const std::size_t n = std::min(plaintext_out.size(), impl_->dec_buf.size());
        std::memcpy(plaintext_out.data(), impl_->dec_buf.data(), n);
        impl_->dec_buf.erase(
            impl_->dec_buf.begin(),
            impl_->dec_buf.begin() + static_cast<std::ptrdiff_t>(n)
        );
        return IoTransfer{.bytes = n, .would_block = false, .closed = false};
    }

    std::array<std::byte, 16384> tmp{};
    auto rec = impl_->socket.Recv(tmp);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->bytes > 0) {
        impl_->enc_in.insert(
            impl_->enc_in.end(),
            tmp.begin(),
            tmp.begin() + static_cast<std::ptrdiff_t>(rec->bytes)
        );
    }
    if (impl_->enc_in.empty()) {
        return IoTransfer{.bytes = 0, .would_block = rec->would_block, .closed = rec->closed};
    }

    std::array<SecBuffer, 4> bufs{
        SecBuffer{static_cast<unsigned long>(impl_->enc_in.size()), SECBUFFER_DATA, impl_->enc_in.data()},
        SecBuffer{0, SECBUFFER_EMPTY, nullptr},
        SecBuffer{0, SECBUFFER_EMPTY, nullptr},
        SecBuffer{0, SECBUFFER_EMPTY, nullptr}
    };
    SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs.data()};
    const SECURITY_STATUS st = DecryptMessage(&impl_->ctxt_handle, &desc, 0, nullptr);

    if (st == SEC_E_INCOMPLETE_MESSAGE) {
        if (rec->closed) {
            return IoTransfer{.bytes = 0, .would_block = false, .closed = true};
        }
        return IoTransfer{.bytes = 0, .would_block = true, .closed = false};
    }
    if (st == SEC_I_CONTEXT_EXPIRED) {
        return IoTransfer{.bytes = 0, .would_block = false, .closed = true};
    }
    if (st != SEC_E_OK && st != SEC_I_RENEGOTIATE) {
        return MakeError(
            ErrorCode::TlsError,
            std::format("DecryptMessage failed: 0x{:08x}", static_cast<unsigned long>(st))
        );
    }

    std::vector<std::byte> extra_bytes;
    for (const auto& b : bufs) {
        if (b.BufferType == SECBUFFER_DATA && b.cbBuffer > 0) {
            const auto* p = static_cast<const std::byte*>(b.pvBuffer);
            impl_->dec_buf.insert(impl_->dec_buf.end(), p, p + b.cbBuffer);
        } else if (b.BufferType == SECBUFFER_EXTRA && b.cbBuffer > 0) {
            const auto* p = static_cast<const std::byte*>(b.pvBuffer);
            extra_bytes.assign(p, p + b.cbBuffer);
        }
    }
    impl_->enc_in = std::move(extra_bytes);

    const std::size_t n = std::min(plaintext_out.size(), impl_->dec_buf.size());
    if (n > 0) {
        std::memcpy(plaintext_out.data(), impl_->dec_buf.data(), n);
        impl_->dec_buf.erase(
            impl_->dec_buf.begin(),
            impl_->dec_buf.begin() + static_cast<std::ptrdiff_t>(n)
        );
    }
    return IoTransfer{.bytes = n, .would_block = (n == 0), .closed = false};
}

} // namespace harbour
