#include "base_window.h"
#include "d2d_factory.h"
#include <windowsx.h>
#include <cstdio>

namespace ui {

namespace {
constexpr const wchar_t* kClassName = L"MouseRecBaseWindow";
HINSTANCE g_hinst = nullptr;
}

const wchar_t* BaseWindow::ClassName() { return kClassName; }

bool BaseWindow::RegisterWndClass(HINSTANCE hinst) {
    g_hinst = hinst;
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = &BaseWindow::WndProc;
    wc.hInstance     = hinst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // 自绘背景, 不用系统刷
    wc.lpszClassName = kClassName;
    return RegisterClassExW(&wc) != 0;
}

BaseWindow::~BaseWindow() {
    Destroy();
}

bool BaseWindow::Create(int width, int height, const wchar_t* title,
                        DWORD ex_style, DWORD style) {
    if (!g_hinst) return false;

    // DPI 缩放: 像素尺寸 -> 实际物理像素
    dpi_scale_ = D2DFactory::Get().DpiScale();
    int px_w = (int)(width  * dpi_scale_);
    int px_h = (int)(height * dpi_scale_);

    // 居中到主显示器
    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int x = (screen_w - px_w) / 2;
    int y = (screen_h - px_h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    hwnd_ = CreateWindowExW(ex_style, kClassName, title, style,
                            x, y, px_w, px_h,
                            nullptr, nullptr, g_hinst, this);
    if (!hwnd_) {
        fprintf(stderr, "[ui] CreateWindowEx 失败: %lu\n", GetLastError());
        return false;
    }
    // 诊断: 写日志文件
    {
        RECT wr; GetWindowRect(hwnd_, &wr);
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_ui.log", "a");
        if (f) {
            fprintf(f, "[ui] 窗口创建 hwnd=%p 请求DIP %dx%d 像素 %dx%d dpi=%.2f "
                    "实际窗口 rect=(%ld,%ld,%ld,%ld) %ldx%ld\n",
                    hwnd_, width, height, px_w, px_h, dpi_scale_,
                    wr.left, wr.top, wr.right, wr.bottom,
                    wr.right - wr.left, wr.bottom - wr.top);
            fclose(f);
        }
    }
    return true;
}

void BaseWindow::Show(int cmd) {
    if (hwnd_) {
        ShowWindow(hwnd_, cmd);
        // 诊断
        RECT wr; GetWindowRect(hwnd_, &wr);
        BOOL vis = IsWindowVisible(hwnd_);
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_ui.log", "a");
        if (f) {
            fprintf(f, "[ui] ShowWindow cmd=%d visible=%d rect=(%ld,%ld,%ld,%ld)\n",
                    cmd, vis, wr.left, wr.top, wr.right, wr.bottom);
            fclose(f);
        }
        // 强制置顶并激活
        SetForegroundWindow(hwnd_);
    }
}
void BaseWindow::Close()       { if (hwnd_) SendMessageW(hwnd_, WM_CLOSE, 0, 0); }
void BaseWindow::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    DiscardRenderTarget();
}

LRESULT CALLBACK BaseWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BaseWindow* self = nullptr;
    if (msg == WM_CREATE) {
        auto cs = reinterpret_cast<CREATESTRUCT*>(lp);
        self = static_cast<BaseWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<BaseWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT BaseWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (OnMessage(msg, wp, lp)) return 0;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;  // 阻止系统刷背景, 避免闪烁

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        static bool first_paint = true;
        bool log_this = first_paint;
        if (log_this) {
            first_paint = false;
            FILE* f = nullptr;
            fopen_s(&f, "mouse_rec_ui.log", "a");
            if (f) {
                fprintf(f, "[ui] WM_PAINT 首次 width=%d height=%d rt=%p\n",
                        width_, height_, rt_.Get());
                fclose(f);
            }
        }
        if (EnsureRenderTarget()) {
            rt_->BeginDraw();
            // 背景: 用不透明背景色 Clear 整个区域(非分层窗不能用透明 Clear)
            rt_->Clear(bg_color_);
            D2D1_RECT_F rc = D2D1::RectF(0, 0, (float)width_, (float)height_);
            if (rounded_) {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, corner_radius_, corner_radius_);
                rt_->FillRoundedRectangle(rr, br_panel_.Get());
                rt_->DrawRoundedRectangle(rr, br_border_.Get(), 1.0f);
            } else {
                rt_->FillRectangle(rc, br_bg_.Get());
            }
            OnRender(rt_.Get());
            HRESULT hr = rt_->EndDraw();
            if (log_this || FAILED(hr)) {
                FILE* f = nullptr;
                fopen_s(&f, "mouse_rec_ui.log", "a");
                if (f) {
                    fprintf(f, "[ui] EndDraw hr=0x%08lX\n", (unsigned long)hr);
                    fclose(f);
                }
            }
            if (hr == D2DERR_RECREATE_TARGET) DiscardRenderTarget();
        }
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_SIZE: {
        // WM_SIZE 的 lp 是像素, 转成 DIP 给布局
        int px_w = LOWORD(lp);
        int px_h = HIWORD(lp);
        width_  = (int)(px_w / dpi_scale_);
        height_ = (int)(px_h / dpi_scale_);
        if (rt_) {
            D2D1_SIZE_U sz = D2D1::SizeU(px_w, px_h);
            rt_->Resize(sz);
        }
        OnLayout(width_, height_);
        Invalidate();
        return 0;
    }

    case WM_DISPLAYCHANGE:
        Invalidate();
        return 0;

    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(lp) / dpi_scale_;
        float y = (float)GET_Y_LPARAM(lp) / dpi_scale_;
        if (CanDrag(x, y)) {
            dragging_ = true;
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };  // 像素
            drag_start_ = pt;
            RECT wr; GetWindowRect(hwnd_, &wr);
            drag_window_origin_ = { wr.left, wr.top };
            SetCapture(hwnd_);
        }
        OnLeftDown(x, y);
        return 0;
    }
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp) / dpi_scale_;
        float y = (float)GET_Y_LPARAM(lp) / dpi_scale_;

        // 鼠标跟踪(进入/离开)
        if (!tracking_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            TrackMouseEvent(&tme);
            tracking_ = true;
            OnMouseEnter();
        }

        if (dragging_) {
            POINT now_screen;
            GetCursorPos(&now_screen);
            int dx = now_screen.x - drag_start_.x;
            int dy = now_screen.y - drag_start_.y;
            SetWindowPos(hwnd_, nullptr,
                         drag_window_origin_.x + dx, drag_window_origin_.y + dy,
                         0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }
        OnLeftMove(x, y);
        return 0;
    }
    case WM_LBUTTONUP: {
        float x = (float)GET_X_LPARAM(lp) / dpi_scale_;
        float y = (float)GET_Y_LPARAM(lp) / dpi_scale_;
        if (dragging_) {
            dragging_ = false;
            ReleaseCapture();
        }
        OnLeftUp(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        OnMouseLeave();
        return 0;

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd_, &pt);
        float x = (float)pt.x / dpi_scale_;
        float y = (float)pt.y / dpi_scale_;
        return NcHitTest(x, y);
    }

    case WM_DPICHANGED: {
        dpi_scale_ = HIWORD(wp) / 96.0f;
        RECT* rc = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd_, nullptr, rc->left, rc->top,
                     rc->right - rc->left, rc->bottom - rc->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        DiscardRenderTarget();
        Invalidate();
        return 0;
    }

    case WM_DESTROY:
        hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

bool BaseWindow::EnsureRenderTarget() {
    if (rt_) return true;
    if (!hwnd_) return false;

    RECT rc;
    GetClientRect(hwnd_, &rc);
    int px_w = rc.right - rc.left;
    int px_h = rc.bottom - rc.top;
    if (px_w <= 0 || px_h <= 0) return false;
    width_  = (int)(px_w / dpi_scale_);
    height_ = (int)(px_h / dpi_scale_);

    D2D1_SIZE_U sz = D2D1::SizeU(px_w, px_h);  // 像素尺寸
    // render target 用 96 DPI: 1 DIP = 1 像素, 这样 D2D 绘制坐标 = 物理像素 = 布局 DIP * dpi_scale
    // 但布局用 DIP, 绘制也用 DIP, 所以需要把 render target 的 DIP 空间映射到像素。
    // 实际: HwndRenderTarget 的 size 是像素, 内部 DPI=96 表示 1 DIP=1 像素,
    // 所以绘制时用 DIP 坐标 = 用像素坐标, 但我们布局是 DIP, 所以绘制前要乘 dpi_scale
    // —— 为简化: 让 render target 用系统 DPI, 绘制坐标 = DIP
    float dpi = D2DFactory::Get().DpiScale() * 96.0f;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi, dpi, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);

    HRESULT hr = D2DFactory::Get().D2D()->CreateHwndRenderTarget(
        props, D2D1::HwndRenderTargetProperties(hwnd_, sz), &rt_);
    if (FAILED(hr)) {
        fprintf(stderr, "[ui] CreateHwndRenderTarget 失败: 0x%08lX\n", (unsigned long)hr);
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_ui.log", "a");
        if (f) { fprintf(f, "[ui] CreateHwndRenderTarget 失败: 0x%08lX\n", (unsigned long)hr); fclose(f); }
        return false;
    }
    {
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_ui.log", "a");
        if (f) { fprintf(f, "[ui] RenderTarget 创建成功 px=%dx%d\n", px_w, px_h); fclose(f); }
    }

    // 创建本地画刷(必须用本 target 创建, 避免跨工厂 D2DERR_WRONG_FACTORY)
    auto& t = D2DFactory::Get();
    auto mk = [&](Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>& br, const D2D1_COLOR_F& c) {
        rt_->CreateSolidColorBrush(c, &br);
    };
    mk(br_bg_,        t.ColorBg());
    mk(br_panel_,      t.ColorBgPanel());
    mk(br_border_,     t.ColorBorder());
    mk(br_text_,       t.ColorText());
    mk(br_textsub_,    t.ColorTextSub());
    mk(br_accent_,     t.ColorAccent());
    mk(br_accentdim_,  t.ColorAccentDim());
    mk(br_danger_,     t.ColorDanger());
    mk(br_dangerdim_,  t.ColorDangerDim());
    mk(br_hudbg_,      t.ColorHudBg());
    mk(br_overlay_,    t.ColorOverlay());
    return true;
}

void BaseWindow::DiscardRenderTarget() {
    // 画刷依赖 rt_, 必须一起释放
    br_overlay_.Reset();
    br_hudbg_.Reset();
    br_dangerdim_.Reset();
    br_danger_.Reset();
    br_accentdim_.Reset();
    br_accent_.Reset();
    br_textsub_.Reset();
    br_text_.Reset();
    br_border_.Reset();
    br_panel_.Reset();
    br_bg_.Reset();
    rt_.Reset();
}

} // namespace ui
