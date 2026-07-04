#pragma once
#include <d3d11.h>
#include <wrl/client.h>

// 用 D3D11 GPU 做高质量双线性缩放。
// 输入源 BGRA (CPU 内存) 上传到 GPU, 采样指定子区域, 放大到目标尺寸, 读回 CPU。
// 复用调用方已创建的 D3D11 设备/上下文, 不新建设备。
class GpuScaler {
public:
    GpuScaler() = default;
    ~GpuScaler();

    // device/context 由调用方提供(通常来自 DesktopDuplicator)。
    // src_w/h: 源全屏分辨率; dst_w/h: 输出分辨率(通常等于 src)。
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context,
              UINT src_w, UINT src_h, UINT dst_w, UINT dst_h);

    // 把 src_bgra (src_w x src_h) 中 (cx,cy,crop_w,crop_h) 子区域
    // 双线性放大到 dst_w x dst_h, 写入 dst_bgra。
    // 全屏模式: cx=cy=0, crop_w=src_w, crop_h=src_h (1:1 拷贝, 走 GPU)。
    bool Scale(const BYTE* src_bgra, UINT src_stride,
               int cx, int cy, UINT crop_w, UINT crop_h,
               BYTE* dst_bgra, UINT dst_stride);

    void Shutdown();

private:
    bool CreateShaders();

    ID3D11Device*          device_  = nullptr;
    ID3D11DeviceContext*   context_ = nullptr;
    UINT src_w_ = 0, src_h_ = 0, dst_w_ = 0, dst_h_ = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D>          src_tex_;    // DYNAMIC, CPU 上传
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> src_srv_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState>       sampler_;    // 双线性
    Microsoft::WRL::ComPtr<ID3D11VertexShader>       vs_;         // SV_VertexID 全屏三角形
    Microsoft::WRL::ComPtr<ID3D11PixelShader>        ps_;         // 采样子区域
    Microsoft::WRL::ComPtr<ID3D11Buffer>             cb_;         // uv_offset + uv_scale
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          rt_tex_;     // render target (dst 尺寸)
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView>   rtv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          staging_;    // CPU 读回
};
