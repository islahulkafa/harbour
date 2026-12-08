#pragma once

#include "ui/platform/com_ptr.hpp"

#include <array>
#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <dxgi1_4.h>

#include "include/core/SkCanvas.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"

namespace harbour {

class D3D12SkiaBackend {
public:
    static constexpr std::uint32_t kBufferCount = 3;

    D3D12SkiaBackend() = default;
    ~D3D12SkiaBackend() noexcept;

    D3D12SkiaBackend(const D3D12SkiaBackend&) = delete;
    D3D12SkiaBackend& operator=(const D3D12SkiaBackend&) = delete;
    D3D12SkiaBackend(D3D12SkiaBackend&&) = delete;
    D3D12SkiaBackend& operator=(D3D12SkiaBackend&&) = delete;

    bool Initialize(HWND hwnd, int width, int height);
    bool Resize(int width, int height);
    void Shutdown() noexcept;

    [[nodiscard]] SkCanvas* BeginFrame();
    bool EndFrame();

    [[nodiscard]] sk_sp<SkFontMgr> FontMgr() const noexcept { return font_mgr_; }
    [[nodiscard]] int Width() const noexcept { return width_; }
    [[nodiscard]] int Height() const noexcept { return height_; }
    [[nodiscard]] bool IsReady() const noexcept { return initialized_ && gr_context_ != nullptr; }

private:
    bool CreateSwapChainBuffers(int width, int height);
    void ReleaseSwapChainBuffers() noexcept;
    void WaitForFrame(std::uint32_t frame_index) noexcept;
    void WaitForGpuIdle() noexcept;
    bool RecoverDevice();

    HWND hwnd_{nullptr};
    int width_{0};
    int height_{0};
    bool initialized_{false};

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swap_chain_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_{nullptr};
    std::uint64_t next_fence_value_{1};
    std::array<std::uint64_t, kBufferCount> frame_fences_{};

    std::array<ComPtr<ID3D12Resource>, kBufferCount> backbuffers_;
    std::array<sk_sp<SkSurface>, kBufferCount> surfaces_;
    std::uint32_t current_frame_index_{0};

    sk_sp<GrDirectContext> gr_context_;
    sk_sp<SkFontMgr> font_mgr_;
};

} // namespace harbour
