#pragma once
// 自绘窗口基类: 无原生边框、D2D 渲染、圆角裁剪、可拖动。
// 子类只需实现 OnRender/OnLayout/OnMouseEvent 等虚函数。
#include <windows.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <wrl/client.h>
#include <functional>

namespace ui {

class BaseWindow {
public:
    virtual ~BaseWindow();

    bool Create(int width, int height, const wchar_t* title,
                DWORD ex_style = 0, DWORD style = WS_OVERLAPPEDWINDOW);
    void Show(int cmd = SW_SHOW);
    void Close();
    void Destroy();

    HWND Hwnd() const { return hwnd_; }

    // 触发重绘
    void Invalidate() { InvalidateRect(hwnd_, nullptr, FALSE); }

    // 客户区尺寸(DIP)
    int Width()  const { return width_; }
    int Height() const { return height_; }

    // DPI 缩放
    float DpiScale() const { return dpi_scale_; }

    // 窗口类注册(App 启动时调用一次)
    static const wchar_t* ClassName();
    static bool RegisterWndClass(HINSTANCE hinst);

protected:
    // 子类实现 -------------------------------------------------
    // 渲染。rt 已 BeginDraw, 子类画完由基类 EndDraw。
    virtual void OnRender(ID2D1RenderTarget* rt) {}
    // 尺寸变化
    virtual void OnLayout(int width, int height) {}
    // 左键按下/移动/抬起 (x,y 为 DIP)
    virtual void OnLeftDown(float x, float y) {}
    virtual void OnLeftMove(float x, float y) {}
    virtual void OnLeftUp(float x, float y) {}
    // 鼠标进入/离开
    virtual void OnMouseEnter() {}
    virtual void OnMouseLeave() {}
    // 自定义消息处理(返回 true 表示已处理, 不走 DefWindowProc)
    virtual bool OnMessage(UINT msg, WPARAM wp, LPARAM lp) { return false; }

    // 是否允许拖动窗口(按住客户区拖动)。默认 false。
    virtual bool CanDrag(float x, float y) const { return false; }

    // 命中测试: 子类可重写以指定哪些区域可拖动(返回 HTCAPTION)
    virtual LRESULT NcHitTest(float x, float y) { return HTCLIENT; }

    // 子类可调 ------------------------------------------------
    void SetRounded(bool rounded, float radius = 8.0f) {
        rounded_ = rounded; corner_radius_ = radius;
    }

    // 工具方法
    D2D1_COLOR_F BgColor() const { return bg_color_; }
    void SetBgColor(const D2D1_COLOR_F& c) { bg_color_ = c; }

    // 本地画刷访问器(子类渲染用)
    ID2D1SolidColorBrush* BrBg()        { return br_bg_.Get(); }
    ID2D1SolidColorBrush* BrBgPanel()   { return br_panel_.Get(); }
    ID2D1SolidColorBrush* BrBorder()    { return br_border_.Get(); }
    ID2D1SolidColorBrush* BrText()      { return br_text_.Get(); }
    ID2D1SolidColorBrush* BrTextSub()   { return br_textsub_.Get(); }
    ID2D1SolidColorBrush* BrAccent()    { return br_accent_.Get(); }
    ID2D1SolidColorBrush* BrAccentDim() { return br_accentdim_.Get(); }
    ID2D1SolidColorBrush* BrDanger()    { return br_danger_.Get(); }
    ID2D1SolidColorBrush* BrDangerDim() { return br_dangerdim_.Get(); }
    ID2D1SolidColorBrush* BrHudBg()     { return br_hudbg_.Get(); }
    ID2D1SolidColorBrush* BrOverlay()   { return br_overlay_.Get(); }

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    bool EnsureRenderTarget();
    void DiscardRenderTarget();

    HWND hwnd_ = nullptr;

    // D2D
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt_;

    // 本地画刷(由 rt_ 创建, 避免跨工厂问题)
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> br_bg_, br_panel_, br_border_,
        br_text_, br_textsub_, br_accent_, br_accentdim_,
        br_danger_, br_dangerdim_, br_hudbg_, br_overlay_;

    // 状态
    int   width_ = 0, height_ = 0;
    float dpi_scale_ = 1.0f;
    bool  rounded_ = true;
    float corner_radius_ = 8.0f;
    D2D1_COLOR_F bg_color_ = { 0.10f, 0.11f, 0.13f, 1.0f };

    // 拖动
    bool  dragging_ = false;
    POINT drag_start_{};        // 屏幕坐标
    POINT drag_window_origin_{};

    // 鼠标跟踪
    bool  tracking_ = false;
};

} // namespace ui
