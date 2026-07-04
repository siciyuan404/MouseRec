#pragma once
// 录制工作线程: 把原来 main.cpp 的录制循环抽出来, 在独立线程运行。
// UI 线程通过 Start/Stop 控制, 通过回调接收状态更新(档位/计时/错误)。
#include "desktop_dup.h"
#include "recorder.h"
#include "cursor.h"
#include "audio_capture.h"
#include "ui/main_window.h"
#include <windows.h>
#include <atomic>
#include <thread>
#include <functional>
#include <string>

class RecordingWorker {
public:
    // 状态回调(在 UI 线程被调用, 通过 PostMessage)
    using OnStateCb   = std::function<void()>;
    using OnErrorCb   = std::function<void(const std::wstring&)>;
    using OnStatsCb   = std::function<void(int frames, int captured, int reused)>;

    ~RecordingWorker();

    // 启动录制(已在 Idle 状态时)。返回 false 表示初始化失败。
    bool Start(const ui::RecSettings& settings,
               OnStateCb on_started,
               OnStateCb on_stopped,
               OnStateCb on_merging,
               OnStatsCb on_stats,
               OnErrorCb on_error);

    // 请求停止(异步), 完成后 on_stopped 被调用。
    void RequestStop();

    // 录制中操作 (线程安全, 内部用 atomic)
    void ToggleFullScreen();   // F6: 全屏/跟随切换
    void ZoomOut();            // F7: 缩小一档
    void ZoomIn();             // F8: 放大一档

    bool IsRunning() const { return running_.load(); }

    // 当前档位 (供 UI 读取, 可能滞后但不影响功能)
    int  CurrentLevel() const { return zoom_level_.load(); }
    int  ElapsedSec() const   { return elapsed_sec_.load(); }

    // 当前裁剪区(供 overlay 画边框)
    void GetCropRect(int& x, int& y, int& w, int& h, bool& fullscreen) const {
        x = crop_x_.load(); y = crop_y_.load();
        w = crop_w_.load(); h = crop_h_.load();
        fullscreen = is_fullscreen_.load();
    }

private:
    void ThreadMain(const ui::RecSettings settings,
                    OnStateCb on_started, OnStateCb on_stopped,
                    OnStateCb on_merging,
                    OnStatsCb on_stats, OnErrorCb on_error);

    // 后台线程 + 同步
    std::thread             thread_;
    std::atomic<bool>       running_{ false };
    std::atomic<bool>       stop_requested_{ false };

    // 操作请求 (UI 线程写, worker 线程读)
    std::atomic<int>        zoom_level_{ 2 };    // 当前档位
    // 用位标志累积多个操作请求(避免 exchange 丢失)
    //   bit0 = toggle_full, bit1 = zoom_out, bit2 = zoom_in
    std::atomic<int>        pending_actions_{ 0 };
    std::atomic<int>        elapsed_sec_{ 0 };

    // 当前裁剪区(供 overlay 读取, 原子读取可能滞后但不影响视觉)
    std::atomic<int>        crop_x_{ 0 };
    std::atomic<int>        crop_y_{ 0 };
    std::atomic<int>        crop_w_{ 0 };
    std::atomic<int>        crop_h_{ 0 };
    std::atomic<bool>       is_fullscreen_{ false };

    // 工作线程私有
    UINT screen_w_ = 0, screen_h_ = 0;
};
