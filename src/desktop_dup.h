#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

// 通过 DXGI Desktop Duplication API 抓取桌面帧（BGRA32）。
// 帧 BGRA 数据直接映射到 staging texture，调用方读取后调用 ReleaseFrame()。
class DesktopDuplicator {
public:
    DesktopDuplicator() = default;
    ~DesktopDuplicator();

    // 初始化 D3D11 设备 + 复制输出（主显示器）。
    bool Init();

    // 抓取下一帧。成功后 *out_data 指向 BGRA 数据，有效期到下一次 Acquire 或 ReleaseFrame。
    // 100ms 超时。若桌面无更新返回 false（调用方可继续循环）。
    bool AcquireFrame(BYTE** out_data, UINT& width, UINT& height, UINT& stride);

    void ReleaseFrame();
    void Shutdown();

    // 暴露 D3D11 设备/上下文, 供 GpuScaler 等模块复用, 避免新建设备
    ID3D11Device*          Device()  { return device_.Get(); }
    ID3D11DeviceContext*   Context() { return context_.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D11Device>            device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext>      context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication>  duplication_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>         staging_; // 复用，避免每帧重建

    UINT width_  = 0;
    UINT height_ = 0;
};
