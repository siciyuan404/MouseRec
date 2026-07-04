#pragma once
// 录制裁剪区边框 overlay (GDI + WS_EX_LAYERED + LWA_COLORKEY)。
// 全屏覆盖、点击穿透、WDA_EXCLUDEFROMCAPTURE 不被录制、红色闪烁边框。
// 用 GDI 而非 D2D: D2D HwndRenderTarget 与 WS_EX_LAYERED 冲突窗口不可见。
#include <windows.h>

namespace ui {

class CropOverlay {
public:
    CropOverlay() = default;
    ~CropOverlay();

    // 创建全屏 overlay 窗口(不显示)。hinst 来自 App。
    bool Create(HINSTANCE hinst);
    void Destroy();

    void Show();
    void Hide();

    // 设置裁剪区(屏幕坐标, 像素)。仅变化时重绘。
    void SetCropRect(int x, int y, int w, int h);
    // 全屏模式下隐藏边框
    void SetFullscreen(bool fullscreen);

    HWND Hwnd() const { return hwnd_; }

private:
    HWND      hwnd_ = nullptr;
    HINSTANCE hinst_ = nullptr;

    int  crop_x_ = 0, crop_y_ = 0, crop_w_ = 0, crop_h_ = 0;
    bool fullscreen_  = false;
    bool blink_on_    = true;

    static constexpr int kTimerId = 1001;
    static constexpr int kTimerMs = 500;  // 闪烁半周期

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void OnPaint(HDC dc);
    void OnTimer();
    void RegisterClass();
};

} // namespace ui
