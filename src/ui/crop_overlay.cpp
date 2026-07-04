#include "crop_overlay.h"

// WDA_EXCLUDEFROMCAPTURE 在 Windows 10 2004 (build 19041) 引入
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace ui {

namespace {
constexpr const wchar_t* kClassName = L"MouseRecCropOverlay";
constexpr COLORREF kColorKey = RGB(0, 0, 0);  // 黑色 = 透明色键
}

CropOverlay::~CropOverlay() {
    Destroy();
}

void CropOverlay::RegisterClass() {
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = &CropOverlay::WndProc;
    wc.hInstance     = hinst_;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // 自绘, 不用系统刷
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);  // 类已注册时返回 0, 无害
}

bool CropOverlay::Create(HINSTANCE hinst) {
    hinst_ = hinst;
    RegisterClass();

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);

    // WS_EX_LAYERED + LWA_COLORKEY: 黑色透明, 只显示红色边框
    // WS_EX_TRANSPARENT: 鼠标点击穿透
    // WS_EX_NOACTIVATE: 不抢焦点
    // WS_EX_TOPMOST: 置顶
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kClassName, L"",
        WS_POPUP,
        0, 0, sw, sh,
        nullptr, nullptr, hinst_, this);

    if (!hwnd_) return false;

    // 色键透明: 纯黑色像素变透明
    SetLayeredWindowAttributes(hwnd_, kColorKey, 0, LWA_COLORKEY);

    // 不被录进视频(Windows 10 2004+)
    SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);

    return true;
}

void CropOverlay::Destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void CropOverlay::Show() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetTimer(hwnd_, kTimerId, kTimerMs, nullptr);
    }
}

void CropOverlay::Hide() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerId);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void CropOverlay::SetCropRect(int x, int y, int w, int h) {
    if (x != crop_x_ || y != crop_y_ || w != crop_w_ || h != crop_h_) {
        crop_x_ = x; crop_y_ = y; crop_w_ = w; crop_h_ = h;
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void CropOverlay::SetFullscreen(bool fullscreen) {
    if (fullscreen != fullscreen_) {
        fullscreen_ = fullscreen;
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

LRESULT CALLBACK CropOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CropOverlay* self = nullptr;
    if (msg == WM_CREATE) {
        auto cs = reinterpret_cast<CREATESTRUCT*>(lp);
        self = static_cast<CropOverlay*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<CropOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;  // 阻止系统刷背景, 避免闪烁

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && self) self->OnPaint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_TIMER:
        if (self && wp == kTimerId) self->OnTimer();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void CropOverlay::OnTimer() {
    blink_on_ = !blink_on_;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void CropOverlay::OnPaint(HDC dc) {
    // 1. 填充黑色背景(色键 = 透明)
    RECT rc;
    GetClientRect(hwnd_, &rc);
    HBRUSH bg = CreateSolidBrush(kColorKey);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // 全屏模式或无效裁剪区: 不画边框
    if (fullscreen_ || crop_w_ <= 0 || crop_h_ <= 0) return;

    // 2. 画红色边框 + 四角标记
    COLORREF red = blink_on_ ? RGB(255, 60, 60) : RGB(120, 35, 35);

    int cx = crop_x_, cy = crop_y_;
    int cw = crop_w_,  ch = crop_h_;
    int corner = 16;

    // 主体边框(3px, 空心矩形)
    HPEN pen = CreatePen(PS_SOLID, 3, red);
    HBRUSH hollow = (HBRUSH)GetStockObject(HOLLOW_BRUSH);
    HPEN   old_pen   = (HPEN)SelectObject(dc, pen);
    HBRUSH old_brush = (HBRUSH)SelectObject(dc, hollow);
    Rectangle(dc, cx, cy, cx + cw, cy + ch);

    // 四角加粗标记(5px L 形, 类似相机取景框)
    HPEN corner_pen = CreatePen(PS_SOLID, 5, red);
    SelectObject(dc, corner_pen);
    // 左上
    MoveToEx(dc, cx, cy, nullptr);          LineTo(dc, cx + corner, cy);
    MoveToEx(dc, cx, cy, nullptr);          LineTo(dc, cx, cy + corner);
    // 右上
    MoveToEx(dc, cx + cw, cy, nullptr);     LineTo(dc, cx + cw - corner, cy);
    MoveToEx(dc, cx + cw, cy, nullptr);     LineTo(dc, cx + cw, cy + corner);
    // 左下
    MoveToEx(dc, cx, cy + ch, nullptr);     LineTo(dc, cx + corner, cy + ch);
    MoveToEx(dc, cx, cy + ch, nullptr);     LineTo(dc, cx, cy + ch - corner);
    // 右下
    MoveToEx(dc, cx + cw, cy + ch, nullptr); LineTo(dc, cx + cw - corner, cy + ch);
    MoveToEx(dc, cx + cw, cy + ch, nullptr); LineTo(dc, cx + cw, cy + ch - corner);

    // 清理 GDI 对象
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(corner_pen);
    DeleteObject(pen);
}

} // namespace ui
