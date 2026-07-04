#pragma once
// 全局 D2D/DWrite 工厂与共享资源(画刷/文字格式)。
// 单例, App 启动时 Init() 一次, 所有窗口复用同一组资源。
// 全部线程亲和: 只能在 UI 线程访问。
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <string>

namespace ui {

// 主题色板(深色现代风)
struct Theme {
    D2D1_COLOR_F bg          = { 0.10f, 0.11f, 0.13f, 1.0f }; // 窗口背景
    D2D1_COLOR_F bg_panel    = { 0.14f, 0.15f, 0.18f, 1.0f }; // GROUPBOX 面板
    D2D1_COLOR_F border      = { 0.24f, 0.25f, 0.28f, 1.0f }; // 边框/分隔线
    D2D1_COLOR_F text        = { 0.95f, 0.95f, 0.96f, 1.0f }; // 主文字
    D2D1_COLOR_F text_sub    = { 0.62f, 0.64f, 0.68f, 1.0f }; // 次要文字
    D2D1_COLOR_F accent      = { 0.35f, 0.66f, 1.00f, 1.0f }; // 强调蓝
    D2D1_COLOR_F accent_dim  = { 0.20f, 0.40f, 0.66f, 1.0f }; // 弱化强调
    D2D1_COLOR_F danger      = { 0.95f, 0.30f, 0.30f, 1.0f }; // REC 红
    D2D1_COLOR_F danger_dim  = { 0.55f, 0.18f, 0.18f, 1.0f }; // REC 红暗
    D2D1_COLOR_F hud_bg      = { 0.05f, 0.05f, 0.06f, 0.78f };// HUD 半透黑
    D2D1_COLOR_F overlay     = { 1.00f, 1.00f, 1.00f, 0.55f };// 边框线
};

// 字号常量(pt, 实际绘制按 DPI 缩放)
namespace FontSize {
    constexpr float Small  = 11.0f;
    constexpr float Body   = 13.0f;
    constexpr float Title  = 16.0f;
    constexpr float Big    = 22.0f;
}

class D2DFactory {
public:
    static D2DFactory& Get();

    // 初始化工厂与共享资源。返回 false 表示失败。
    bool Init();
    void Shutdown();

    // 工厂
    ID2D1Factory*          D2D()       { return d2d_.Get(); }
    IDWriteFactory*        DWrite()    { return dw_.Get(); }

    // 画刷由各窗口自己的 render target 创建(跨 target 使用会报 D2DERR_WRONG_FACTORY)
    // 这里只提供颜色, 窗口在 EnsureRenderTarget 后创建本地画刷
    D2D1_COLOR_F ColorBg()        const { return theme_.bg; }
    D2D1_COLOR_F ColorBgPanel()   const { return theme_.bg_panel; }
    D2D1_COLOR_F ColorBorder()    const { return theme_.border; }
    D2D1_COLOR_F ColorText()      const { return theme_.text; }
    D2D1_COLOR_F ColorTextSub()   const { return theme_.text_sub; }
    D2D1_COLOR_F ColorAccent()    const { return theme_.accent; }
    D2D1_COLOR_F ColorAccentDim() const { return theme_.accent_dim; }
    D2D1_COLOR_F ColorDanger()    const { return theme_.danger; }
    D2D1_COLOR_F ColorDangerDim() const { return theme_.danger_dim; }
    D2D1_COLOR_F ColorHudBg()     const { return theme_.hud_bg; }
    D2D1_COLOR_F ColorOverlay()   const { return theme_.overlay; }

    // 文字格式
    IDWriteTextFormat*     FormatSmall() { return f_small_.Get(); }
    IDWriteTextFormat*     FormatBody()  { return f_body_.Get(); }
    IDWriteTextFormat*     FormatTitle() { return f_title_.Get(); }
    IDWriteTextFormat*     FormatBig()   { return f_big_.Get(); }

    const Theme&           theme() const { return theme_; }

    // DPI 缩放: pt -> dip
    float PtToDip(float pt) const { return pt * dpi_scale_; }
    float DpiScale() const { return dpi_scale_; }

    // 刷新 DPI(主显示器), 用于 WM_DPICHANGED
    void RefreshDpi();

private:
    D2DFactory() = default;
    ~D2DFactory();
    D2DFactory(const D2DFactory&)            = delete;
    D2DFactory& operator=(const D2DFactory&) = delete;

    bool MakeFormat(IDWriteTextFormat** out, float size_pt, DWRITE_FONT_WEIGHT weight);

    Microsoft::WRL::ComPtr<ID2D1Factory>       d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory>     dw_;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> f_small_, f_body_, f_title_, f_big_;

    Theme theme_;
    float dpi_scale_ = 1.0f;  // 96 DPI = 1.0
};

} // namespace ui
