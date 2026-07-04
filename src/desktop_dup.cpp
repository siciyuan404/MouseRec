#include "desktop_dup.h"
#include <cstdio>

DesktopDuplicator::~DesktopDuplicator() {
    Shutdown();
}

bool DesktopDuplicator::Init() {
    // 1. 创建 D3D11 硬件设备。
    //    必须用 HARDWARE：WARP 设备是 "Microsoft Basic Render Driver"，无物理输出，
    //    EnumOutputs 会失败，无法做 Desktop Duplication。
    D3D_FEATURE_LEVEL feature_levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
    };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        feature_levels, 3, D3D11_SDK_VERSION,
        &device_, nullptr, &context_);
    if (FAILED(hr)) {
        fprintf(stderr, "[dup] D3D11CreateDevice failed: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 2. 取 IDXGIDevice → IDXGIAdapter → IDXGIOutput（主显示器）
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    if (FAILED(device_.As(&dxgi_device))) return false;
    if (FAILED(dxgi_device->GetParent(IID_PPV_ARGS(&adapter)))) return false;
    if (FAILED(adapter->EnumOutputs(0, &output))) {
        fprintf(stderr, "[dup] EnumOutputs(0) failed\n");
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
    if (FAILED(output.As(&output1))) return false;

    // 3. DuplicateOutput
    hr = output1->DuplicateOutput(device_.Get(), &duplication_);
    if (FAILED(hr)) {
        if (hr == E_ACCESSDENIED) {
            fprintf(stderr, "[dup] DuplicateOutput 被拒绝（已有其他进程在录屏？）\n");
        } else {
            fprintf(stderr, "[dup] DuplicateOutput failed: 0x%08lX\n", (unsigned long)hr);
        }
        return false;
    }

    // 记录输出分辨率（用于创建 staging texture）
    DXGI_OUTDUPL_DESC dup_desc{};
    duplication_->GetDesc(&dup_desc);
    width_  = dup_desc.ModeDesc.Width;
    height_ = dup_desc.ModeDesc.Height;
    printf("[dup] 主输出 %ux%u @%uHz\n", width_, height_, dup_desc.ModeDesc.RefreshRate.Numerator);
    return true;
}

bool DesktopDuplicator::AcquireFrame(BYTE** out_data, UINT& width, UINT& height, UINT& stride) {
    if (!duplication_) return false;

    // 释放上一帧 — D3D11 要求: Map 后必须 Unmap 才能 reset 或重新 Map
    // 之前 staging_.Reset() 跳过了 Unmap, D3D11 内部状态错乱, 后续 Map 偶尔 SEH
    if (staging_) {
        context_->Unmap(staging_.Get(), 0);
        staging_.Reset();
    }
    duplication_->ReleaseFrame();

    DXGI_OUTDUPL_FRAME_INFO frame_info{};
    Microsoft::WRL::ComPtr<IDXGIResource> resource;
    HRESULT hr = duplication_->AcquireNextFrame(100, &frame_info, &resource);
    if (FAILED(hr)) {
        // DXGI_ERROR_WAIT_TIMEOUT(0x887A0027) 表示 100ms 内桌面无更新,属正常;
        // 其他错误码值得打印
        if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
            fprintf(stderr, "[dup] AcquireNextFrame failed: 0x%08lX\n", (unsigned long)hr);
        }
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> desktop_tex;
    if (FAILED(resource.As(&desktop_tex))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    desktop_tex->GetDesc(&desc);

    // 复用 staging texture；分辨率变化时重建
    if (!staging_ || desc.Width != width_ || desc.Height != height_) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage          = D3D11_USAGE_STAGING;
        staging_desc.BindFlags      = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags      = 0;
        if (FAILED(device_->CreateTexture2D(&staging_desc, nullptr, &staging_))) {
            return false;
        }
        width_  = desc.Width;
        height_ = desc.Height;
    }

    context_->CopyResource(staging_.Get(), desktop_tex.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    *out_data = reinterpret_cast<BYTE*>(mapped.pData);
    width   = desc.Width;
    height  = desc.Height;
    stride  = mapped.RowPitch;
    return true;
}

void DesktopDuplicator::ReleaseFrame() {
    if (staging_) {
        context_->Unmap(staging_.Get(), 0);
        staging_.Reset();
    }
    if (duplication_) {
        duplication_->ReleaseFrame();
    }
}

void DesktopDuplicator::Shutdown() {
    ReleaseFrame();
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
}
