#pragma once
// App: 应用协调器。
// 职责: 启动 D2D、创建主窗、注册全局热键、串联 MainWindow↔RecordingWorker、管理状态机。
// 生命周期: 一个进程一个 App 实例, Run() 阻塞直到退出。
#include "ui/d2d_factory.h"
#include "ui/main_window.h"
#include "ui/crop_overlay.h"
#include "recording_worker.h"
#include <windows.h>
#include <string>

class App {
public:
    App();
    ~App();

    // 启动应用。hinst 来自 WinMain。返回退出码。
    int Run(HINSTANCE hinst, int cmd_show);

private:
    enum class State { Idle, Recording, Merging };

    // 注册/注销全局热键
    bool RegisterHotkeys();
    void UnregisterHotkeys();

    // 录制 worker 回调 (在工作线程被触发, 通过 PostMessage 转发到 UI 线程)
    void OnWorkerStarted();
    void OnWorkerStopped();
    void OnWorkerMerging();
    void OnWorkerStats(int frames, int captured, int reused);
    void OnWorkerError(const std::wstring& msg);

    // UI 线程处理 (收到 PostMessage 后调用)
    void HandleStarted();
    void HandleStopped();
    void HandleMerging();
    void HandleError(const std::wstring& msg);

    // overlay 更新(定时器触发)
    void UpdateOverlay();

    // MainWindow 回调
    void OnStartClicked(const ui::RecSettings& s);
    void OnCloseClicked();

    // 自定义窗口消息 (worker → UI 线程)
    static constexpr UINT WM_APP_STARTED = WM_APP + 1;
    static constexpr UINT WM_APP_STOPPED = WM_APP + 2;
    static constexpr UINT WM_APP_STATS   = WM_APP + 3;
    static constexpr UINT WM_APP_ERROR   = WM_APP + 4;
    static constexpr UINT WM_APP_MERGING = WM_APP + 5;
    static constexpr UINT WM_APP_TIMER   = WM_APP + 6;  // overlay 更新定时器
    static constexpr int kOverlayTimerId = 2001;
    static constexpr int kMergeTimerId   = 2002;
    static constexpr int kOverlayTimerMs = 33;  // ~30fps 更新 overlay
    static constexpr int kMergeTimerMs   = 60;  // 合成按钮动画

    State            state_ = State::Idle;
    ui::MainWindow   main_win_;
    ui::CropOverlay  overlay_;
    RecordingWorker  worker_;

    HINSTANCE        hinst_ = nullptr;
    HWND             msg_hwnd_ = nullptr;  // 隐藏消息窗口, 接收 WM_APP 消息
    bool             hotkeys_registered_ = false;

    // 录制开始时间 (用于显示计时)
    LARGE_INTEGER    rec_start_qpc_{};
    LARGE_INTEGER    qpc_freq_{};

    // 错误消息暂存(从 worker 线程传到 UI 线程)
    std::wstring     last_error_;

    // 注册隐藏消息窗口(用于接收 WM_APP 消息 + 热键 WM_HOTKEY)
    bool CreateMessageWindow();
    static LRESULT CALLBACK MsgWndProc(HWND, UINT, WPARAM, LPARAM);
};
