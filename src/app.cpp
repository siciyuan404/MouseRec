#include "app.h"
#include "crash/ring_log.h"
#include <mfapi.h>
#include <shellscalingapi.h>
#include <cstdio>
#include <thread>

namespace {
App* g_app = nullptr;

constexpr int HOTKEY_START   = 1;  // F9
constexpr int HOTKEY_STOP    = 2;  // F10
constexpr int HOTKEY_TOGGLE  = 3;  // F6
constexpr int HOTKEY_ZOOMOUT = 4;  // F7
constexpr int HOTKEY_ZOOMIN  = 5;  // F8
}

App::App()  { g_app = this; }
App::~App() {
    UnregisterHotkeys();
    if (msg_hwnd_) DestroyWindow(msg_hwnd_);
    if (g_app == this) g_app = nullptr;
}

int App::Run(HINSTANCE hinst, int cmd_show) {
    hinst_ = hinst;

    // 调试输出(用 OutputDebugString, 不依赖控制台)
    OutputDebugStringW(L"[app] Run() 开始\n");

    // DPI 感知
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
    }
    OutputDebugStringW(L"[app] DPI 设置完成\n");

    // COM (UI 线程用 STA)
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        MessageBoxW(nullptr, L"COM 初始化失败", L"错误", MB_ICONERROR);
        return 1;
    }

    // Media Foundation
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) {
        MessageBoxW(nullptr, L"Media Foundation 初始化失败", L"错误", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    // D2D 工厂
    if (!ui::D2DFactory::Get().Init()) {
        MessageBoxW(nullptr, L"D2D 初始化失败", L"错误", MB_ICONERROR);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    // 注册窗口类
    if (!ui::BaseWindow::RegisterWndClass(hinst)) {
        MessageBoxW(nullptr, L"窗口类注册失败", L"错误", MB_ICONERROR);
        ui::D2DFactory::Get().Shutdown();
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    // 隐藏消息窗口(接收 WM_APP 消息 + WM_HOTKEY)
    if (!CreateMessageWindow()) {
        ui::D2DFactory::Get().Shutdown();
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    // 主控制窗(无边框 + 自绘)
    // WS_POPUP 让窗口无原生边框; 不用 WS_EX_LAYERED(与 D2D HWND render target 冲突)
    main_win_.Create(500, 650, L"MouseFollow Recorder",
                     WS_EX_APPWINDOW,
                     WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX);

    // 屏幕分辨率
    {
        HDC dc = GetDC(nullptr);
        int sw = GetSystemMetricsForDpi(SM_CXSCREEN, GetDpiForSystem());
        int sh = GetSystemMetricsForDpi(SM_CYSCREEN, GetDpiForSystem());
        ReleaseDC(nullptr, dc);
        main_win_.SetScreenSize((UINT)sw, (UINT)sh);
    }

    // 回调
    main_win_.SetOnStart([this](const ui::RecSettings& s) { OnStartClicked(s); });
    main_win_.SetOnClose([this]() { OnCloseClicked(); });

    // 全局热键
    RegisterHotkeys();

    // 显示
    main_win_.Show(SW_SHOWNORMAL);

    // QPC 频率
    QueryPerformanceFrequency(&qpc_freq_);

    // 消息循环
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // 清理
    if (state_ == State::Recording) {
        worker_.RequestStop();
        while (worker_.IsRunning()) Sleep(50);
    } else if (state_ == State::Merging) {
        while (worker_.IsRunning()) Sleep(50);
    }
    KillTimer(msg_hwnd_, kOverlayTimerId);
    KillTimer(msg_hwnd_, kMergeTimerId);
    overlay_.Destroy();

    UnregisterHotkeys();
    main_win_.Destroy();
    ui::D2DFactory::Get().Shutdown();
    MFShutdown();
    CoUninitialize();
    return (int)msg.wParam;
}

bool App::CreateMessageWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = &App::MsgWndProc;
    wc.hInstance     = hinst_;
    wc.lpszClassName = L"MouseRecMsgWindow";
    RegisterClassExW(&wc);

    msg_hwnd_ = CreateWindowExW(0, L"MouseRecMsgWindow", L"", 0,
                                0, 0, 0, 0, HWND_MESSAGE, nullptr, hinst_, nullptr);
    return msg_hwnd_ != nullptr;
}

LRESULT CALLBACK App::MsgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app) {
        switch (msg) {
        case WM_HOTKEY:
            switch ((int)wp) {
            case HOTKEY_START:   // F9
                if (g_app->state_ == State::Idle) {
                    g_app->OnStartClicked(g_app->main_win_.Settings());
                }
                return 0;
            case HOTKEY_STOP:    // F10
                if (g_app->state_ == State::Recording) g_app->worker_.RequestStop();
                return 0;
            case HOTKEY_TOGGLE:  // F6
                if (g_app->state_ == State::Recording) g_app->worker_.ToggleFullScreen();
                return 0;
            case HOTKEY_ZOOMOUT: // F7
                if (g_app->state_ == State::Recording) g_app->worker_.ZoomOut();
                return 0;
            case HOTKEY_ZOOMIN:  // F8
                if (g_app->state_ == State::Recording) g_app->worker_.ZoomIn();
                return 0;
            }
            break;

        case WM_APP_STARTED: g_app->HandleStarted(); return 0;
        case WM_APP_STOPPED: g_app->HandleStopped(); return 0;
        case WM_APP_MERGING: g_app->HandleMerging(); return 0;
        case WM_APP_ERROR:   g_app->HandleError(g_app->last_error_); return 0;
        case WM_APP_STATS:   return 0;
        case WM_TIMER:
            if (wp == kOverlayTimerId) {
                g_app->UpdateOverlay();
                return 0;
            }
            if (wp == kMergeTimerId) {
                g_app->main_win_.StepMergeAnimation();
                return 0;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool App::RegisterHotkeys() {
    if (hotkeys_registered_) return true;
    auto reg = [&](int id, UINT mod, UINT vk) -> bool {
        return RegisterHotKey(msg_hwnd_, id, mod, vk) != 0;
    };
    bool ok = true;
    ok &= reg(HOTKEY_START,   0, VK_F9);
    ok &= reg(HOTKEY_STOP,    0, VK_F10);
    ok &= reg(HOTKEY_TOGGLE,  0, VK_F6);
    ok &= reg(HOTKEY_ZOOMOUT, 0, VK_F7);
    ok &= reg(HOTKEY_ZOOMIN,  0, VK_F8);
    if (!ok) {
        // 热键冲突提示(非致命)
        MessageBoxW(nullptr, L"部分热键注册失败, 可能与其他软件冲突。\nUI 按钮仍可用。",
                    L"提示", MB_ICONWARNING | MB_OK);
    }
    hotkeys_registered_ = ok;
    return ok;
}

void App::UnregisterHotkeys() {
    if (!hotkeys_registered_ || !msg_hwnd_) return;
    UnregisterHotKey(msg_hwnd_, HOTKEY_START);
    UnregisterHotKey(msg_hwnd_, HOTKEY_STOP);
    UnregisterHotKey(msg_hwnd_, HOTKEY_TOGGLE);
    UnregisterHotKey(msg_hwnd_, HOTKEY_ZOOMOUT);
    UnregisterHotKey(msg_hwnd_, HOTKEY_ZOOMIN);
    hotkeys_registered_ = false;
}

// ===== MainWindow 回调 =====
void App::OnStartClicked(const ui::RecSettings& s) {
    LOG("[app] OnStartClicked state=%d worker_running=%d",
        (int)state_, worker_.IsRunning());

    if (state_ == State::Recording) {
        worker_.RequestStop();
        return;
    }
    if (state_ != State::Idle) return;

    // 统一处理输出文件名: 用户未通过"浏览"指定路径时, 每次录制自动生成时间戳名
    // (F9 热键和点击 REC 都走这里)
    ui::RecSettings settings = s;
    bool need_auto_name = settings.output_path.empty()
                       || settings.output_path == L"output.mp4"
                       || settings.output_path.rfind(L"Rec_", 0) == 0;
    if (need_auto_name) {
        time_t now = time(nullptr);
        tm lt{};
        localtime_s(&lt, &now);
        wchar_t buf[64];
        swprintf_s(buf, L"Rec_%04d%02d%02d_%02d%02d%02d.mp4",
                   lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                   lt.tm_hour, lt.tm_min, lt.tm_sec);
        settings.output_path = buf;
        main_win_.SetSettings(settings);  // 同步回 UI 显示
    }

    state_ = State::Recording;
    main_win_.SetRecording(true);
    QueryPerformanceCounter(&rec_start_qpc_);

    bool ok = worker_.Start(settings,
        [this]() { PostMessageW(msg_hwnd_, WM_APP_STARTED, 0, 0); },
        [this]() { PostMessageW(msg_hwnd_, WM_APP_STOPPED, 0, 0); },
        [this]() { PostMessageW(msg_hwnd_, WM_APP_MERGING, 0, 0); },
        [this](int f, int c, int r) {
            PostMessageW(msg_hwnd_, WM_APP_STATS, (WPARAM)f, (LPARAM)((UINT64)c | ((UINT64)r << 32)));
        },
        [this](const std::wstring& msg) {
            g_app->last_error_ = msg;
            PostMessageW(msg_hwnd_, WM_APP_ERROR, 0, 0);
        });
    if (!ok) {
        LOG("[app] worker_.Start 返回 false");
        state_ = State::Idle;
        main_win_.SetRecording(false);
        main_win_.SetMerging(false);
    }
}

void App::OnCloseClicked() {
    if (state_ == State::Recording) {
        if (MessageBoxW(main_win_.Hwnd(),
                        L"正在录制, 确定退出? 录制将停止并合并输出。",
                        L"确认", MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return;
        }
        worker_.RequestStop();
        while (worker_.IsRunning()) Sleep(50);
    } else if (state_ == State::Merging) {
        while (worker_.IsRunning()) Sleep(50);
    }
    PostQuitMessage(0);
}

// ===== Worker 回调(工作线程触发 → PostMessage 转发到 UI 线程) =====
void App::OnWorkerStarted() { PostMessageW(msg_hwnd_, WM_APP_STARTED, 0, 0); }
void App::OnWorkerStopped() { PostMessageW(msg_hwnd_, WM_APP_STOPPED, 0, 0); }
void App::OnWorkerMerging() { PostMessageW(msg_hwnd_, WM_APP_MERGING, 0, 0); }
void App::OnWorkerStats(int frames, int captured, int reused) {
    PostMessageW(msg_hwnd_, WM_APP_STATS, (WPARAM)frames,
                 (LPARAM)((UINT64)captured | ((UINT64)reused << 32)));
}
void App::OnWorkerError(const std::wstring& msg) {
    last_error_ = msg;
    PostMessageW(msg_hwnd_, WM_APP_ERROR, 0, 0);
}

// ===== UI 线程处理 =====
void App::HandleStarted() {
    printf("[app] 录制已开始\n");

    // 创建并显示红色闪烁边框 overlay
    if (overlay_.Create(hinst_)) {
        overlay_.Show();
        // 启动 overlay 更新定时器(~30fps 读取 worker 裁剪区)
        SetTimer(msg_hwnd_, kOverlayTimerId, kOverlayTimerMs, nullptr);
    } else {
        LOG("[app] overlay_.Create 失败");
    }
}

void App::HandleMerging() {
    LOG("[app] HandleMerging");
    KillTimer(msg_hwnd_, kOverlayTimerId);
    overlay_.Destroy();
    state_ = State::Merging;
    main_win_.SetMerging(true);
    SetTimer(msg_hwnd_, kMergeTimerId, kMergeTimerMs, nullptr);
}

void App::HandleStopped() {
    LOG("[app] HandleStopped");

    // 停止 overlay
    KillTimer(msg_hwnd_, kOverlayTimerId);
    KillTimer(msg_hwnd_, kMergeTimerId);
    overlay_.Destroy();

    state_ = State::Idle;
    main_win_.SetMerging(false);
    main_win_.SetRecording(false);
}

void App::UpdateOverlay() {
    if (state_ != State::Recording) return;
    if (!overlay_.Hwnd()) return;

    // 从 worker 读取当前裁剪区, 更新 overlay
    int x, y, w, h;
    bool fs;
    worker_.GetCropRect(x, y, w, h, fs);
    overlay_.SetCropRect(x, y, w, h);
    overlay_.SetFullscreen(fs);
}

void App::HandleError(const std::wstring& msg) {
    KillTimer(msg_hwnd_, kOverlayTimerId);
    KillTimer(msg_hwnd_, kMergeTimerId);
    overlay_.Destroy();
    MessageBoxW(main_win_.Hwnd(), msg.c_str(), L"录制错误", MB_ICONERROR);
    state_ = State::Idle;
    main_win_.SetMerging(false);
    main_win_.SetRecording(false);
}
