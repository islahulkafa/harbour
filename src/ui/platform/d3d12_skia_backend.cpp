#include "ui/platform/d3d12_skia_backend.hpp"

#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/d3d/GrD3DBackendContext.h"
#include "include/gpu/ganesh/d3d/GrD3DBackendSurface.h"
#include "include/gpu/ganesh/d3d/GrD3DDirectContext.h"
#include "include/gpu/ganesh/d3d/GrD3DTypes.h"
#include "include/ports/SkTypeface_win.h"

#include <algorithm>

namespace harbour {

D3D12SkiaBackend::~D3D12SkiaBackend() noexcept { Shutdown(); }

bool D3D12SkiaBackend::Initialize(HWND hwnd, int width, int height) {
    Shutdown();
    hwnd_ = hwnd;
    width_ = std::max(1, width);
    height_ = std::max(1, height);

    if (font_mgr_ == nullptr) {
        font_mgr_ = SkFontMgr_New_DirectWrite();
    }

    UINT dxgi_flags = 0;
#ifndef NDEBUG
    ComPtr<ID3D12Debug> debug_controller;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_ID3D12Debug, debug_controller.PutVoid()))) {
        debug_controller->EnableDebugLayer();
        dxgi_flags |= DXGI_CREATE_FACTORY_DEBUG;
    }
#endif

    if (FAILED(CreateDXGIFactory2(dxgi_flags, IID_IDXGIFactory4, factory_.PutVoid()))) {
        if (FAILED(CreateDXGIFactory2(0, IID_IDXGIFactory4, factory_.PutVoid()))) {
            return false;
        }
    }

    for (UINT idx = 0; factory_->EnumAdapters1(idx, adapter_.Put()) != DXGI_ERROR_NOT_FOUND;
         ++idx) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter_->GetDesc1(&desc);
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0U) {
            adapter_.Reset();
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter_.Get(), D3D_FEATURE_LEVEL_11_0, IID_ID3D12Device,
                                        device_.PutVoid()))) {
            break;
        }
        adapter_.Reset();
    }

    if (!device_) {
        ComPtr<IDXGIAdapter1> warp;
        if (SUCCEEDED(factory_->EnumWarpAdapter(IID_IDXGIAdapter1, warp.PutVoid()))) {
            if (SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_ID3D12Device,
                                            device_.PutVoid()))) {
                adapter_ = std::move(warp);
            }
        }
    }
    if (!device_) {
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (FAILED(
            device_->CreateCommandQueue(&queue_desc, IID_ID3D12CommandQueue, queue_.PutVoid()))) {
        return false;
    }

    if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, fence_.PutVoid()))) {
        return false;
    }
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fence_event_ == nullptr) {
        return false;
    }
    next_fence_value_ = 1;
    frame_fences_.fill(0);

    DXGI_SWAP_CHAIN_DESC1 sc_desc{};
    sc_desc.Width = static_cast<UINT>(width_);
    sc_desc.Height = static_cast<UINT>(height_);
    sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = kBufferCount;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swap_chain1;
    if (FAILED(factory_->CreateSwapChainForHwnd(queue_.Get(), hwnd_, &sc_desc, nullptr, nullptr,
                                                swap_chain1.Put()))) {
        return false;
    }
    factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    if (FAILED(swap_chain1->QueryInterface(IID_IDXGISwapChain3, swap_chain_.PutVoid()))) {
        return false;
    }

    GrD3DBackendContext backend_ctx{};
    backend_ctx.fAdapter.retain(adapter_.Get());
    backend_ctx.fDevice.retain(device_.Get());
    backend_ctx.fQueue.retain(queue_.Get());
    backend_ctx.fProtectedContext = GrProtected::kNo;
    gr_context_ = GrDirectContexts::MakeD3D(backend_ctx);
    if (!gr_context_) {
        return false;
    }

    if (!CreateSwapChainBuffers(width_, height_)) {
        return false;
    }
    initialized_ = true;
    return true;
}

bool D3D12SkiaBackend::Resize(int width, int height) {
    if (!initialized_ || !swap_chain_) {
        return false;
    }
    const int safe_w = std::max(1, width);
    const int safe_h = std::max(1, height);
    if (safe_w == width_ && safe_h == height_ && surfaces_[0] != nullptr) {
        return true;
    }

    WaitForGpuIdle();
    ReleaseSwapChainBuffers();

    const HRESULT hr =
        swap_chain_->ResizeBuffers(kBufferCount, static_cast<UINT>(safe_w),
                                   static_cast<UINT>(safe_h), DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return RecoverDevice();
    }
    if (FAILED(hr)) {
        return false;
    }

    width_ = safe_w;
    height_ = safe_h;
    return CreateSwapChainBuffers(width_, height_);
}

void D3D12SkiaBackend::Shutdown() noexcept {
    initialized_ = false;
    if (queue_ && fence_) {
        WaitForGpuIdle();
    }
    ReleaseSwapChainBuffers();
    if (gr_context_) {
        gr_context_->abandonContext();
        gr_context_.reset();
    }
    swap_chain_.Reset();
    if (fence_event_ != nullptr) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    fence_.Reset();
    queue_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory_.Reset();
}

SkCanvas* D3D12SkiaBackend::BeginFrame() {
    if (!initialized_ || !swap_chain_ || !gr_context_) {
        return nullptr;
    }
    current_frame_index_ = swap_chain_->GetCurrentBackBufferIndex();
    WaitForFrame(current_frame_index_);

    SkSurface* surface = surfaces_[current_frame_index_].get();
    if (surface == nullptr) {
        return nullptr;
    }
    return surface->getCanvas();
}

bool D3D12SkiaBackend::EndFrame() {
    if (!initialized_ || !swap_chain_ || !gr_context_) {
        return false;
    }
    SkSurface* surface = surfaces_[current_frame_index_].get();
    if (surface == nullptr) {
        return false;
    }

    gr_context_->flush(surface, SkSurfaces::BackendSurfaceAccess::kPresent, GrFlushInfo{});
    if (!gr_context_->submit(GrSyncCpu::kNo)) {
        return RecoverDevice();
    }

    const HRESULT hr = swap_chain_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return RecoverDevice();
    }
    if (FAILED(hr)) {
        return false;
    }

    const std::uint64_t signal_val = next_fence_value_++;
    if (SUCCEEDED(queue_->Signal(fence_.Get(), signal_val))) {
        frame_fences_[current_frame_index_] = signal_val;
    }
    return true;
}

bool D3D12SkiaBackend::CreateSwapChainBuffers(int width, int height) {
    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        if (FAILED(swap_chain_->GetBuffer(i, IID_ID3D12Resource, backbuffers_[i].PutVoid()))) {
            return false;
        }
        GrD3DTextureResourceInfo info{};
        info.fResource.retain(backbuffers_[i].Get());
        info.fResourceState = D3D12_RESOURCE_STATE_PRESENT;
        info.fFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        info.fSampleCount = 1;
        info.fLevelCount = 1;

        const GrBackendRenderTarget rt = GrBackendRenderTargets::MakeD3D(width, height, info);
        surfaces_[i] =
            SkSurfaces::WrapBackendRenderTarget(gr_context_.get(), rt, kTopLeft_GrSurfaceOrigin,
                                                kRGBA_8888_SkColorType, nullptr, nullptr);
        if (!surfaces_[i]) {
            return false;
        }
    }
    return true;
}

void D3D12SkiaBackend::ReleaseSwapChainBuffers() noexcept {
    if (gr_context_) {
        gr_context_->flushAndSubmit(GrSyncCpu::kYes);
    }
    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        surfaces_[i].reset();
        backbuffers_[i].Reset();
    }
    if (gr_context_) {
        gr_context_->freeGpuResources();
    }
}

void D3D12SkiaBackend::WaitForFrame(std::uint32_t frame_index) noexcept {
    const std::uint64_t val = frame_fences_[frame_index];
    if (val == 0 || !fence_ || fence_event_ == nullptr) {
        return;
    }
    if (fence_->GetCompletedValue() < val) {
        fence_->SetEventOnCompletion(val, fence_event_);
        WaitForSingleObjectEx(fence_event_, INFINITE, FALSE);
    }
}

void D3D12SkiaBackend::WaitForGpuIdle() noexcept {
    if (!queue_ || !fence_ || fence_event_ == nullptr) {
        return;
    }
    const std::uint64_t val = next_fence_value_++;
    if (SUCCEEDED(queue_->Signal(fence_.Get(), val))) {
        if (fence_->GetCompletedValue() < val) {
            fence_->SetEventOnCompletion(val, fence_event_);
            WaitForSingleObjectEx(fence_event_, INFINITE, FALSE);
        }
    }
    frame_fences_.fill(val);
}

bool D3D12SkiaBackend::RecoverDevice() {
    const HWND hwnd = hwnd_;
    const int w = width_;
    const int h = height_;
    Shutdown();
    return hwnd != nullptr && Initialize(hwnd, w, h);
}

} // namespace harbour
