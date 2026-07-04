#include "d2d_factory.h"
#include <windows.h>
#include <shellscalingapi.h>  // GetDpiForMonitor
#include <cstdio>

namespace ui {

D2DFactory& D2DFactory::Get() {
    static D2DFactory instance;
    return instance;
}

D2DFactory::~D2DFactory() {
    Shutdown();
}

bool D2DFactory::Init() {
    RefreshDpi();

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                   __uuidof(ID2D1Factory), nullptr,
                                   (void**)&d2d_);
    if (FAILED(hr)) {
        fprintf(stderr, "[d2d] D2D1CreateFactory 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                             __uuidof(IDWriteFactory),
                             (IUnknown**)&dw_);
    if (FAILED(hr)) {
        fprintf(stderr, "[d2d] DWriteCreateFactory 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 文字格式(DWrite 工厂创建, 可跨 target 共享)
    if (!MakeFormat(&f_small_, FontSize::Small, DWRITE_FONT_WEIGHT_NORMAL))   return false;
    if (!MakeFormat(&f_body_,  FontSize::Body,  DWRITE_FONT_WEIGHT_NORMAL))   return false;
    if (!MakeFormat(&f_title_, FontSize::Title, DWRITE_FONT_WEIGHT_SEMI_BOLD))return false;
    if (!MakeFormat(&f_big_,   FontSize::Big,   DWRITE_FONT_WEIGHT_BOLD))     return false;

    return true;
}

void D2DFactory::Shutdown() {
    f_big_.Reset();
    f_title_.Reset();
    f_body_.Reset();
    f_small_.Reset();

    dw_.Reset();
    d2d_.Reset();
}

bool D2DFactory::MakeFormat(IDWriteTextFormat** out, float size_pt, DWRITE_FONT_WEIGHT weight) {
    // 字体族: 中文用微软雅黑, 英文 fallback 到 Segoe UI
    HRESULT hr = dw_->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr,
        weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        size_pt * dpi_scale_, L"", out);
    if (FAILED(hr)) {
        fprintf(stderr, "[d2d] CreateTextFormat 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    // 默认对齐: 左对齐 + 顶部基线
    (*out)->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return true;
}

void D2DFactory::RefreshDpi() {
    // 优先用 Win10 的 GetDpiForWindow/ForSystem; 回退到 SHcore
    HMONITOR mon = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
    UINT x = 0, y = 0;
    if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y)) && x > 0) {
        dpi_scale_ = (float)x / 96.0f;
    } else {
        // GetDeviceCaps 兜底
        HDC dc = GetDC(nullptr);
        int log = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
        dpi_scale_ = (log > 0) ? (float)log / 96.0f : 1.0f;
    }
}

} // namespace ui
