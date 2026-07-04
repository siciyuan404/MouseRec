#include "scaler.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>

// HLSL 源码: 全屏三角形 VS + bicubic 缩放 + 锐化 PS
// UV 映射: uv_offset + uv * uv_scale, 把 [0,1] 映射到源纹理的裁剪子区域
// 关键: D3D NDC 中 y=1 是顶部, y=-1 是底部(与 OpenGL 一致)。
//   纹理坐标 v=0 采样纹理行0(顶部)。
//   所以屏幕顶部(ndc.y=1)要对应 uv.y=0(采样纹理顶部),
//   屏幕底部(ndc.y=-1)对应 uv.y=1(采样纹理底部)。
//   即 uv.y = 1 - (ndc.y 的 [0,1] 映射)。
//
// 缩放: 放大时用 bicubic (Catmull-Rom), 比双线性更锐利;
//       缩小或 1:1 时退化为双线性(避免无谓开销)。
//       bicubic 采 4x4=16 次, 移动端 GPU 完全无压力。
// 锐化: 放大后做 3x3 unsharp mask, 增强边缘对比度。
static const char* kShaderSrc = R"(
cbuffer CB : register(b0) {
    float2 uv_offset;
    float2 uv_scale;
    float2 texel_size;   // 1/src_w, 1/src_h
    float  sharp_amount; // 锐化强度, 0=关闭, 0.5~1.0 常用
};
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    o.pos = float4((id==0)?-1.0:(id==2?3.0:-1.0),
                   (id==0)?-1.0:(id==1?3.0:-1.0),
                   0.0, 1.0);
    o.uv  = float2((id==0)?0.0:(id==2?2.0:0.0),
                   (id==0)?0.0:(id==1?2.0:0.0));
    return o;
}
Texture2D srcTex : register(t0);
SamplerState samp : register(s0);

// Catmull-Rom bicubic 权重函数
// 权重和必须归一化到 1, 否则颜色会过曝(漏除 6 会导致 6 倍亮度 → 一片白)
float4 cubic(float v) {
    float v2 = v * v;
    float v3 = v2 * v;
    return float4(
        -0.5 * v3 + v2 - 0.5 * v,
         1.5 * v3 - 2.5 * v2 + 1.0,
        -1.5 * v3 + 2.0 * v2 + 0.5 * v,
         0.5 * v3 - 0.5 * v2);
}

// Bicubic 采样 (Catmull-Rom), 4x4=16 次采样
float4 sampleBicubic(float2 uv) {
    float2 pixel = uv / texel_size - 0.5;
    float2 f = frac(pixel);
    float4 xc = cubic(f.x);
    float4 yc = cubic(f.y);
    float2 base = (floor(pixel) + 0.5) * texel_size;
    float4 color = 0;
    [unroll] for (int j = 0; j < 4; ++j) {
        [unroll] for (int i = 0; i < 4; ++i) {
            float2 off = float2(i - 1, j - 1) * texel_size;
            float w = xc[i] * yc[j];
            color += srcTex.Sample(samp, base + off) * w;
        }
    }
    return color;
}

float4 PSMain(VSOut i) : SV_Target {
    float2 uv = uv_offset + i.uv * uv_scale;

    // 放大场景 (uv_scale < 1) 用 bicubic; 否则用双线性
    float scale_max = max(uv_scale.x, uv_scale.y);
    float4 color;
    if (scale_max < 0.999) {
        color = sampleBicubic(uv);
    } else {
        color = srcTex.Sample(samp, uv);
    }

    // 3x3 unsharp mask 锐化
    // sharpened = original + amount * (original - blurred)
    // blurred 用 3x3 平均近似
    if (sharp_amount > 0.001) {
        float2 ts = texel_size;
        float4 blur = 0;
        blur += srcTex.Sample(samp, uv + float2(-ts.x, -ts.y));
        blur += srcTex.Sample(samp, uv + float2( 0,    -ts.y));
        blur += srcTex.Sample(samp, uv + float2( ts.x, -ts.y));
        blur += srcTex.Sample(samp, uv + float2(-ts.x,  0));
        blur += srcTex.Sample(samp, uv + float2( ts.x,  0));
        blur += srcTex.Sample(samp, uv + float2(-ts.x,  ts.y));
        blur += srcTex.Sample(samp, uv + float2( 0,     ts.y));
        blur += srcTex.Sample(samp, uv + float2( ts.x,  ts.y));
        blur /= 8.0;
        color = saturate(color + (color - blur) * sharp_amount);
    }
    return color;
}
)";

GpuScaler::~GpuScaler() { Shutdown(); }

bool GpuScaler::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                     UINT src_w, UINT src_h, UINT dst_w, UINT dst_h) {
    device_  = device;
    context_ = context;
    src_w_ = src_w; src_h_ = src_h;
    dst_w_ = dst_w; dst_h_ = dst_h;

    // 1. 源纹理: DYNAMIC, CPU 写入, BGRA
    D3D11_TEXTURE2D_DESC src_desc{};
    src_desc.Width          = src_w;
    src_desc.Height         = src_h;
    src_desc.MipLevels      = 1;
    src_desc.ArraySize      = 1;
    src_desc.Format         = DXGI_FORMAT_B8G8R8A8_UNORM;
    src_desc.SampleDesc.Count = 1;
    src_desc.Usage          = D3D11_USAGE_DYNAMIC;
    src_desc.BindFlags      = D3D11_BIND_SHADER_RESOURCE;
    src_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateTexture2D(&src_desc, nullptr, &src_tex_))) {
        fprintf(stderr, "[scaler] CreateTexture2D(src) failed\n");
        return false;
    }
    if (FAILED(device_->CreateShaderResourceView(src_tex_.Get(), nullptr, &src_srv_))) {
        fprintf(stderr, "[scaler] CreateShaderResourceView failed\n");
        return false;
    }

    // 2. Sampler: 双线性插值, clamp 寻址(裁剪边界不 bleed)
    D3D11_SAMPLER_DESC samp_desc{};
    samp_desc.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp_desc.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp_desc.MaxAnisotropy  = 1;
    samp_desc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
    samp_desc.MaxLOD         = D3D11_FLOAT32_MAX;
    if (FAILED(device_->CreateSamplerState(&samp_desc, &sampler_))) {
        fprintf(stderr, "[scaler] CreateSamplerState failed\n");
        return false;
    }

    // 3. 渲染目标纹理: dst 尺寸, BGRA
    D3D11_TEXTURE2D_DESC rt_desc{};
    rt_desc.Width            = dst_w;
    rt_desc.Height           = dst_h;
    rt_desc.MipLevels        = 1;
    rt_desc.ArraySize        = 1;
    rt_desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
    rt_desc.SampleDesc.Count = 1;
    rt_desc.Usage            = D3D11_USAGE_DEFAULT;
    rt_desc.BindFlags        = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device_->CreateTexture2D(&rt_desc, nullptr, &rt_tex_))) {
        fprintf(stderr, "[scaler] CreateTexture2D(rt) failed\n");
        return false;
    }
    if (FAILED(device_->CreateRenderTargetView(rt_tex_.Get(), nullptr, &rtv_))) {
        fprintf(stderr, "[scaler] CreateRenderTargetView failed\n");
        return false;
    }

    // 4. staging: 读回 CPU
    D3D11_TEXTURE2D_DESC stg_desc = rt_desc;
    stg_desc.Usage          = D3D11_USAGE_STAGING;
    stg_desc.BindFlags      = 0;
    stg_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device_->CreateTexture2D(&stg_desc, nullptr, &staging_))) {
        fprintf(stderr, "[scaler] CreateTexture2D(staging) failed\n");
        return false;
    }

    if (!CreateShaders()) return false;

    // 5. 常量缓冲: uv_offset(8) + uv_scale(8) + texel_size(8) + sharp_amount(4) + pad(4) = 32 字节
    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth        = 32;  // 必须是 16 的倍数
    cb_desc.Usage            = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags        = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&cb_desc, nullptr, &cb_))) {
        fprintf(stderr, "[scaler] CreateBuffer(cb) failed\n");
        return false;
    }

    printf("[scaler] init %ux%u -> %ux%u (GPU bicubic + sharpen)\n", src_w, src_h, dst_w, dst_h);
    return true;
}

bool GpuScaler::CreateShaders() {
    Microsoft::WRL::ComPtr<ID3DBlob> vs_blob, ps_blob, err_blob;
    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

    HRESULT hr = D3DCompile(kShaderSrc, strlen(kShaderSrc), nullptr,
                            nullptr, nullptr, "VSMain", "vs_5_0", flags, 0, &vs_blob, &err_blob);
    if (FAILED(hr)) {
        fprintf(stderr, "[scaler] VS compile failed: 0x%08lX %.*s\n",
                (unsigned long)hr,
                err_blob ? (int)err_blob->GetBufferSize() : 0,
                err_blob ? (char*)err_blob->GetBufferPointer() : "");
        return false;
    }
    hr = D3DCompile(kShaderSrc, strlen(kShaderSrc), nullptr,
                    nullptr, nullptr, "PSMain", "ps_5_0", flags, 0, &ps_blob, &err_blob);
    if (FAILED(hr)) {
        fprintf(stderr, "[scaler] PS compile failed: 0x%08lX %.*s\n",
                (unsigned long)hr,
                err_blob ? (int)err_blob->GetBufferSize() : 0,
                err_blob ? (char*)err_blob->GetBufferPointer() : "");
        return false;
    }
    if (FAILED(device_->CreateVertexShader(vs_blob->GetBufferPointer(),
                                           vs_blob->GetBufferSize(), nullptr, &vs_))) {
        fprintf(stderr, "[scaler] CreateVertexShader failed\n");
        return false;
    }
    if (FAILED(device_->CreatePixelShader(ps_blob->GetBufferPointer(),
                                          ps_blob->GetBufferSize(), nullptr, &ps_))) {
        fprintf(stderr, "[scaler] CreatePixelShader failed\n");
        return false;
    }
    return true;
}

bool GpuScaler::Scale(const BYTE* src_bgra, UINT src_stride,
                      int cx, int cy, UINT crop_w, UINT crop_h,
                      BYTE* dst_bgra, UINT dst_stride) {
    if (!device_ || !context_) return false;

    // 1. 上传源 BGRA 到 src_tex_
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(src_tex_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    if (src_stride == src_w_ * 4 && mapped.RowPitch == src_w_ * 4) {
        memcpy(mapped.pData, src_bgra, (size_t)src_w_ * 4 * src_h_);
    } else {
        UINT row_bytes = src_w_ * 4;
        for (UINT y = 0; y < src_h_; ++y) {
            memcpy((BYTE*)mapped.pData + (size_t)y * mapped.RowPitch,
                   src_bgra + (size_t)y * src_stride, row_bytes);
        }
    }
    context_->Unmap(src_tex_.Get(), 0);

    // 2. 更新常量缓冲: UV offset/scale + texel_size + sharp_amount
    //    uv_offset = (cx, cy) / src_size
    //    uv_scale  = (crop_w, crop_h) / src_size  (放大时 < 1)
    //    texel_size = (1/src_w, 1/src_h)  供 bicubic/unsharp 使用
    //    sharp_amount = 放大时锐化, 全屏(1:1)时不锐化
    struct CBData {
        float uv_offset[2];
        float uv_scale[2];
        float texel_size[2];
        float sharp_amount;
        float pad;
    };
    CBData cbd;
    cbd.uv_offset[0] = (float)cx / (float)src_w_;
    cbd.uv_offset[1] = (float)cy / (float)src_h_;
    cbd.uv_scale[0]  = (float)crop_w / (float)src_w_;
    cbd.uv_scale[1]  = (float)crop_h / (float)src_h_;
    cbd.texel_size[0] = 1.0f / (float)src_w_;
    cbd.texel_size[1] = 1.0f / (float)src_h_;
    // 放大场景锐化, 1:1 (全屏) 不锐化避免噪声放大
    cbd.sharp_amount = (crop_w < src_w_ || crop_h < src_h_) ? 0.85f : 0.0f;

    D3D11_MAPPED_SUBRESOURCE cb_mapped{};
    if (FAILED(context_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cb_mapped))) return false;
    memcpy(cb_mapped.pData, &cbd, sizeof(cbd));
    context_->Unmap(cb_.Get(), 0);

    // 3. 设置渲染管线
    ID3D11RenderTargetView* rtvs[] = { rtv_.Get() };
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    // 显式禁用 blend, 防止上一帧 RT 残留导致重影
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    // 清空 RT, 确保无残留(全屏三角形虽覆盖整个 RT, 保险起见)
    float clear_color[4] = { 0.f, 0.f, 0.f, 1.f };
    context_->ClearRenderTargetView(rtv_.Get(), clear_color);
    ID3D11ShaderResourceView* srvs[] = { src_srv_.Get() };
    context_->PSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samps[] = { sampler_.Get() };
    context_->PSSetSamplers(0, 1, samps);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = { cb_.Get() };
    context_->VSSetConstantBuffers(0, 1, cbs);
    context_->PSSetConstantBuffers(0, 1, cbs);
    // VS 用 SV_VertexID, 不需要输入布局/顶点缓冲
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    D3D11_VIEWPORT vp{};
    vp.Width    = (float)dst_w_;
    vp.Height   = (float)dst_h_;
    vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);

    // 4. 绘制全屏三角形 (3 顶点)
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* null_srvs[] = { nullptr };
    context_->PSSetShaderResources(0, 1, null_srvs);
    ID3D11RenderTargetView* null_rtvs[] = { nullptr };
    context_->OMSetRenderTargets(1, null_rtvs, nullptr);

    // 5. 拷到 staging 并读回 CPU
    context_->CopyResource(staging_.Get(), rt_tex_.Get());
    D3D11_MAPPED_SUBRESOURCE stg_mapped{};
    if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &stg_mapped))) return false;
    UINT dst_row_bytes = dst_w_ * 4;
    if (stg_mapped.RowPitch == dst_stride) {
        memcpy(dst_bgra, stg_mapped.pData, (size_t)dst_stride * dst_h_);
    } else {
        for (UINT y = 0; y < dst_h_; ++y) {
            memcpy(dst_bgra + (size_t)y * dst_stride,
                   (BYTE*)stg_mapped.pData + (size_t)y * stg_mapped.RowPitch, dst_row_bytes);
        }
    }
    context_->Unmap(staging_.Get(), 0);
    return true;
}

void GpuScaler::Shutdown() {
    staging_.Reset();
    rtv_.Reset();
    rt_tex_.Reset();
    cb_.Reset();
    ps_.Reset();
    vs_.Reset();
    sampler_.Reset();
    src_srv_.Reset();
    src_tex_.Reset();
    device_  = nullptr;
    context_ = nullptr;
}
