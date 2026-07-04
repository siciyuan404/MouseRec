#include "recording_worker.h"
#include "crash/ring_log.h"
#include "scaler.h"
#include <mfapi.h>
#include <cstdio>
#include <cstdarg>
#include <algorithm>

// SEH 异常转 C++ 异常 (需 /EHa, 在 CMakeLists 中设置)
// 让访问违规等 SEH 异常能被 try/catch 捕获, 避免静默崩溃
#include <eh.h>

// Zoom 档位(与 main.cpp 保持一致)
namespace {
constexpr float ZOOM_SCALES[] = { 1.00f, 0.75f, 0.60f, 0.45f, 0.33f };
constexpr int   ZOOM_LEVELS   = sizeof(ZOOM_SCALES) / sizeof(ZOOM_SCALES[0]);
constexpr float SMOOTH        = 0.35f;

struct CropSize { UINT w, h; };

UINT EvenNearestWithin(double value, UINT limit) {
    UINT v = value > 2.0 ? (UINT)(value + 0.5) : 2u;
    if (v > limit) v = limit;
    if (v & 1u) {
        if (v < limit) ++v;
        else --v;
    }
    if (v < 2u) v = 2u;
    return v;
}

UINT EvenFloorScaled(UINT value, float scale) {
    UINT v = (UINT)(value * scale);
    v &= ~1u;
    return (std::max)(2u, v);
}

CropSize CropSizeForLevel(int level, UINT screen_w, UINT screen_h, int aspect_num, int aspect_den) {
    if (aspect_num <= 0 || aspect_den <= 0) {
        aspect_num = 16;
        aspect_den = 9;
    }

    UINT base_w = screen_w & ~1u;
    UINT base_h = screen_h & ~1u;
    if ((UINT64)screen_w * (UINT64)aspect_den > (UINT64)screen_h * (UINT64)aspect_num) {
        base_h = screen_h & ~1u;
        base_w = EvenNearestWithin((double)base_h * aspect_num / aspect_den, screen_w);
    } else {
        base_w = screen_w & ~1u;
        base_h = EvenNearestWithin((double)base_w * aspect_den / aspect_num, screen_h);
    }

    return { EvenFloorScaled(base_w, ZOOM_SCALES[level]),
             EvenFloorScaled(base_h, ZOOM_SCALES[level]) };
}
}

RecordingWorker::~RecordingWorker() {
    RequestStop();
    if (thread_.joinable()) thread_.join();
}

bool RecordingWorker::Start(const ui::RecSettings& settings,
                             OnStateCb on_started,
                             OnStateCb on_stopped,
                             OnStateCb on_merging,
                             OnStatsCb on_stats,
                             OnErrorCb on_error) {
    if (running_.load()) return false;

    // 确保旧线程已结束并回收(std::thread 对 joinable 对象赋值会 std::terminate)
    if (thread_.joinable()) thread_.join();

    stop_requested_.store(false);
    zoom_level_.store(settings.default_level);
    pending_actions_.store(0);
    elapsed_sec_.store(0);

    running_.store(true);
    thread_ = std::thread(&RecordingWorker::ThreadMain, this,
                          settings, std::move(on_started),
                          std::move(on_stopped), std::move(on_merging),
                          std::move(on_stats), std::move(on_error));
    return true;
}

void RecordingWorker::RequestStop() {
    if (!running_.load()) return;
    stop_requested_.store(true);
}

void RecordingWorker::ToggleFullScreen() {
    if (!running_.load()) return;
    pending_actions_.fetch_or(1);  // bit0
}
void RecordingWorker::ZoomOut() {
    if (!running_.load()) return;
    pending_actions_.fetch_or(2);  // bit1
}
void RecordingWorker::ZoomIn() {
    if (!running_.load()) return;
    pending_actions_.fetch_or(4);  // bit2
}

void RecordingWorker::ThreadMain(const ui::RecSettings settings,
                                  OnStateCb on_started, OnStateCb on_stopped,
                                  OnStateCb on_merging,
                                  OnStatsCb on_stats, OnErrorCb on_error) {
    // 诊断日志(转发到 RingLog + 文件日志)
    auto log = [&](const char* msg) {
        LOG("[worker] %s", msg);
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_worker.log", "a");
        if (f) { fprintf(f, "[worker] %s\n", msg); fclose(f); }
    };
    auto logf = [&](const char* fmt, ...) {
        va_list ap1; va_start(ap1, fmt);
        char buf[256];
        vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap1);
        va_end(ap1);
        LOG("[worker] %s", buf);
        FILE* f = nullptr;
        fopen_s(&f, "mouse_rec_worker.log", "a");
        if (!f) return;
        fprintf(f, "[worker] ");
        va_list ap2; va_start(ap2, fmt); vfprintf(f, fmt, ap2); va_end(ap2);
        fprintf(f, "\n"); fclose(f);
    };
    log("ThreadMain 进入");

    // 工作线程内 COM 初始化(MF 需要)
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_ok = SUCCEEDED(hr);
    if (!com_ok) log("CoInitializeEx 失败");

    auto signal_started = [&] { if (on_started) on_started(); };
    auto signal_stopped = [&] { if (on_stopped) on_stopped(); };
    auto signal_merging = [&] { if (on_merging) on_merging(); };
    auto signal_error  = [&](const std::wstring& msg) { if (on_error) on_error(msg); };
    auto signal_stats  = [&](int f, int c, int r) { if (on_stats) on_stats(f, c, r); };

    UINT fps = (UINT)settings.fps;
    DWORD bitrate = (DWORD)settings.bitrate_mbps * 1'000'000;
    LONGLONG frame_dur_100ns = 10'000'000LL / fps;
    LONGLONG total_100ns     = (LONGLONG)settings.duration_sec * 10'000'000LL;
    int aspect_num = settings.aspect_num > 0 ? settings.aspect_num : 16;
    int aspect_den = settings.aspect_den > 0 ? settings.aspect_den : 9;

    DesktopDuplicator dup;
    log("DesktopDuplicator Init 前");
    if (!dup.Init()) {
        signal_error(L"DesktopDuplicator 初始化失败");
        log("DesktopDuplicator Init 失败");
        running_.store(false);
        if (com_ok) CoUninitialize();
        signal_stopped();
        return;
    }
    log("DesktopDuplicator Init 成功");

    // 抓首帧拿屏幕尺寸
    BYTE* data = nullptr;
    UINT init_width = 0, init_height = 0, stride = 0;
    {
        int tries = 0;
        while (!dup.AcquireFrame(&data, init_width, init_height, stride) && ++tries < 50) {
            Sleep(50);
        }
        if (!data) {
            dup.Shutdown();
            signal_error(L"首帧抓取失败");
            running_.store(false);
            if (com_ok) CoUninitialize();
            signal_stopped();
            return;
        }
    }
    // 保存屏幕尺寸(后续循环中不使用被 AcquireFrame 修改的 width/height)
    const UINT screen_w = init_width;
    const UINT screen_h = init_height;
    screen_w_ = screen_w;
    screen_h_ = screen_h;
    logf("屏幕尺寸 %ux%u, 画幅 %d:%d", screen_w, screen_h, aspect_num, aspect_den);

    std::vector<BYTE> last_frame((size_t)screen_w * 4 * screen_h);
    for (UINT y = 0; y < screen_h; ++y) {
        memcpy(last_frame.data() + (size_t)y * screen_w * 4,
               data + (size_t)y * stride, (size_t)screen_w * 4);
    }
    dup.ReleaseFrame();

    CursorCompositor cursor;
    if (!cursor.Init(screen_w, screen_h)) {
        dup.Shutdown();
        signal_error(L"光标合成器初始化失败");
        running_.store(false);
        if (com_ok) CoUninitialize();
        signal_stopped();
        return;
    }

    CropSize output_size = CropSizeForLevel(0, screen_w, screen_h, aspect_num, aspect_den);
    UINT output_w = output_size.w;
    UINT output_h = output_size.h;
    UINT output_stride = output_w * 4;

    GpuScaler scaler;
    if (!scaler.Init(dup.Device(), dup.Context(), screen_w, screen_h, output_w, output_h)) {
        dup.Shutdown();
        signal_error(L"缩放器初始化失败");
        running_.store(false);
        if (com_ok) CoUninitialize();
        signal_stopped();
        return;
    }

    std::vector<BYTE> out_buf((size_t)output_stride * output_h);

    Recorder rec;
    int zoom_level = zoom_level_.load();
    int last_follow_level = zoom_level;
    CropSize init_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
    UINT init_w = init_size.w;
    UINT init_h = init_size.h;

    // ===== 音频采集(WASAPI Loopback) =====
    AudioCapture audio_cap;
    bool audio_ok = audio_cap.Init(100);
    AudioParams audio_params;
    if (audio_ok) {
        audio_params.enabled = true;
        audio_params.sample_rate = audio_cap.SampleRate();
        audio_params.channels = audio_cap.Channels();
        audio_params.bits_per_sample = audio_cap.BytesPerSample() * 8;
        audio_params.avg_bitrate = 192000;  // AAC 192 kbps
        logf("音频采集启动: %uHz %uch %ubits",
             audio_params.sample_rate, audio_params.channels, audio_params.bits_per_sample);
    } else {
        log("音频采集启动失败, 仅录制视频");
    }

    if (!rec.Init(settings.output_path.c_str(), output_w, output_h, fps, 1, bitrate, audio_params)) {
        audio_cap.Shutdown();
        scaler.Shutdown();
        dup.Shutdown();
        signal_error(L"Recorder 初始化失败");
        running_.store(false);
        if (com_ok) CoUninitialize();
        signal_stopped();
        return;
    }

    signal_started();
    logf("录制循环开始, 输出 %ux%u, 初始裁剪 %ux%u, 档位 %d", output_w, output_h, init_w, init_h, zoom_level);

    LARGE_INTEGER freq, start;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    int next_frame_idx = 0;
    int captured = 0, reused = 0;
    float cur_cx_f = 0.f, cur_cy_f = 0.f;
    {
        bool fixed_fullscreen = (init_w == screen_w && init_h == screen_h);
        if (fixed_fullscreen) {
            cur_cx_f = 0.0f;
            cur_cy_f = 0.0f;
        } else {
            POINT mp{}; GetCursorPos(&mp);
            int ttx = mp.x - (int)init_w / 2;
            int tty = mp.y - (int)init_h / 2;
            ttx = (std::max)(0, (std::min)(ttx, (int)screen_w - (int)init_w));
            tty = (std::max)(0, (std::min)(tty, (int)screen_h - (int)init_h));
            cur_cx_f = (float)ttx;
            cur_cy_f = (float)tty;
        }
    }

    // SEH 异常捕获: 防止访问违规等导致静默崩溃
    // (需 /EHa 编译选项, try/catch(...) 才能捕获 SEH)
    bool crash_caught = false;
    try {
    while (!stop_requested_.load()) {
        // 处理 UI 操作请求(位标志, 按顺序 toggle -> out -> in)
        int actions = pending_actions_.exchange(0);
        if (actions) {
            // F6: 全幅/跟随切换
            if (actions & 1) {
                if (zoom_level == 0) {
                    zoom_level = last_follow_level;
                    POINT mp{}; GetCursorPos(&mp);
                    CropSize follow_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
                    UINT cw = follow_size.w;
                    UINT ch = follow_size.h;
                    int ttx = mp.x - (int)cw / 2;
                    int tty = mp.y - (int)ch / 2;
                    ttx = (std::max)(0, (std::min)(ttx, (int)screen_w - (int)cw));
                    tty = (std::max)(0, (std::min)(tty, (int)screen_h - (int)ch));
                    cur_cx_f = (float)ttx;
                    cur_cy_f = (float)tty;
                } else {
                    last_follow_level = zoom_level;
                    zoom_level = 0;
                }
                zoom_level_.store(zoom_level);
                CropSize new_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
                logf("F6 切换: 档位 %d, 尺寸 %ux%u", zoom_level, new_size.w, new_size.h);
                rec.ForceKeyFrame();
            }
            // F7: 缩小一档(往全幅方向)
            if (actions & 2) {
                if (zoom_level > 0) {
                    --zoom_level;
                    zoom_level_.store(zoom_level);
                    CropSize new_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
                    logf("F7 缩小: 档位 %d, 尺寸 %ux%u", zoom_level, new_size.w, new_size.h);
                rec.ForceKeyFrame();
                }
            }
            // F8: 放大一档(往最窄方向)
            if (actions & 4) {
                if (zoom_level < ZOOM_LEVELS - 1) {
                    ++zoom_level;
                    zoom_level_.store(zoom_level);
                    CropSize new_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
                    logf("F8 放大: 档位 %d, 尺寸 %ux%u", zoom_level, new_size.w, new_size.h);
                rec.ForceKeyFrame();
                }
            }
        }

        // 达到最大时长(0 = 无限制)
        if (total_100ns > 0 && (LONGLONG)next_frame_idx * frame_dur_100ns >= total_100ns) {
            log("达到最大时长");
            break;
        }

        LONGLONG pts_100ns = (LONGLONG)next_frame_idx * frame_dur_100ns;

        // 抓帧 — 用临时变量接收, 检测尺寸变化避免越界
        UINT frame_w = screen_w, frame_h = screen_h;
        bool got_new = dup.AcquireFrame(&data, frame_w, frame_h, stride);
        if (got_new) {
            // 仅当返回尺寸和初始一致时拷贝, 避免越界
            if (frame_w == screen_w && frame_h == screen_h) {
                for (UINT y = 0; y < screen_h; ++y) {
                    memcpy(last_frame.data() + (size_t)y * screen_w * 4,
                           data + (size_t)y * stride, (size_t)screen_w * 4);
                }
            }
            dup.ReleaseFrame();
            ++captured;
        } else {
            ++reused;
        }

        cursor.Composite(last_frame.data(), screen_w * 4, screen_w, screen_h, 0, 0);

        // 裁剪区
        CropSize crop_size = CropSizeForLevel(zoom_level, screen_w, screen_h, aspect_num, aspect_den);
        UINT crop_w = crop_size.w;
        UINT crop_h = crop_size.h;
        int  cx = 0, cy = 0;
        bool fixed_fullscreen = (crop_w == screen_w && crop_h == screen_h);
        if (fixed_fullscreen) {
            cur_cx_f = 0.0f;
            cur_cy_f = 0.0f;
        } else {
            POINT mp{};
            GetCursorPos(&mp);
            int target_cx = mp.x - (int)crop_w / 2;
            int target_cy = mp.y - (int)crop_h / 2;
            target_cx = (std::max)(0, (std::min)(target_cx, (int)screen_w - (int)crop_w));
            target_cy = (std::max)(0, (std::min)(target_cy, (int)screen_h - (int)crop_h));
            if (zoom_level == 0) {
                cur_cx_f = (float)target_cx;
                cur_cy_f = (float)target_cy;
            } else {
                cur_cx_f += (float)(target_cx - cur_cx_f) * SMOOTH;
                cur_cy_f += (float)(target_cy - cur_cy_f) * SMOOTH;
            }
            cx = (int)cur_cx_f;
            cy = (int)cur_cy_f;
        }

        // 更新裁剪区原子变量(供 UI overlay 读取)
        crop_x_.store(cx);
        crop_y_.store(cy);
        crop_w_.store((int)crop_w);
        crop_h_.store((int)crop_h);
        is_fullscreen_.store(zoom_level == 0 && crop_w == screen_w && crop_h == screen_h);

        const BYTE* src = cursor.Data();
        UINT src_stride = cursor.Stride();
        if (!scaler.Scale(src, src_stride, cx, cy, crop_w, crop_h,
                          out_buf.data(), output_stride)) {
            logf("Scale 失败 帧=%d 裁剪=%ux%u 输出=%ux%u", next_frame_idx, crop_w, crop_h, output_w, output_h);
            signal_error(L"缩放帧失败");
            break;
        }

        if (!rec.WriteFrame(out_buf.data(), output_stride, output_w, output_h,
                            pts_100ns, frame_dur_100ns)) {
            logf("WriteFrame 失败 帧=%d 输出=%ux%u", next_frame_idx, output_w, output_h);
            signal_error(L"写帧失败");
            break;
        }

        // ===== 拉取音频并写入 =====
        // 音频 PTS 用主循环 QPC 基准(与视频同一基准, 避免漂移)。
        // 采集到的数据是"过去一段时间"的音频, 故 PTS = now - duration。
        if (audio_ok) {
            BYTE* pcm = nullptr;
            UINT32 audio_frames = 0;
            UINT32 audio_bytes = audio_cap.ReadAvailable(&pcm, &audio_frames);
            if (audio_bytes > 0 && audio_frames > 0 && pcm) {
                LARGE_INTEGER aqpc;
                QueryPerformanceCounter(&aqpc);
                LONGLONG now_pts = (aqpc.QuadPart - start.QuadPart) * 10000000LL / freq.QuadPart;
                LONGLONG audio_dur = (LONGLONG)audio_frames * 10000000LL / audio_cap.SampleRate();
                LONGLONG audio_pts = now_pts - audio_dur;
                if (audio_pts < 0) audio_pts = 0;
                rec.WriteAudio(pcm, audio_frames, audio_pts, audio_dur);
            }
        }

        ++next_frame_idx;
        // 每 300 帧记录一次进度
        if (next_frame_idx % 300 == 0) {
            logf("帧 %d (新 %d 重用 %d) 档位 %d 尺寸 %ux%u",
                 next_frame_idx, captured, reused, zoom_level, crop_w, crop_h);
        }
        // 更新计时(每秒通知一次)
        int sec = (int)(next_frame_idx / fps);
        if (sec != elapsed_sec_.load()) {
            elapsed_sec_.store(sec);
            signal_stats(next_frame_idx, captured, reused);
        }

        // 帧节拍
        LONGLONG target_qpc = start.QuadPart +
            (LONGLONG)next_frame_idx * freq.QuadPart / fps;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        LONGLONG wait_ticks = target_qpc - now.QuadPart;
        if (wait_ticks > 0) {
            Sleep((DWORD)(wait_ticks * 1000 / freq.QuadPart));
        }
    }
    } catch (...) {
        // SEH 异常(如访问违规)或 C++ 异常被捕获
        crash_caught = true;
        logf("!!! 录制循环异常捕获, 帧 %d, 档位 %d", next_frame_idx, zoom_level);
    }

    printf("[worker] 录制结束, %d 帧(新帧 %d, 重用 %d), 开始合并...\n",
           next_frame_idx, captured, reused);
    log("录制循环结束, 开始 Finalize");
    signal_stats(next_frame_idx, captured, reused);
    signal_merging();

    // Finalize 也放入 try/catch: 合并时若发生 SEH 异常(如 GDI/MF 内部访问违规),
    // 不会被上面 while 循环的 try/catch 捕获, 导致进程崩溃 (crash log 0xE0000005)
    bool ok = false;
    try {
        ok = rec.Finalize();
    } catch (...) {
        log("!!! Finalize 异常捕获");
        crash_caught = true;
    }
    log("Finalize 完成");
    rec.Shutdown();
    audio_cap.Shutdown();
    scaler.Shutdown();
    dup.Shutdown();
    log("Shutdown 完成");

    if (crash_caught) {
        signal_error(L"录制过程中发生异常(可能是显卡驱动或系统问题)");
    } else if (!ok) {
        signal_error(L"合并失败, 请检查临时分段文件");
    } else {
        printf("[worker] 完成 -> %ls\n", settings.output_path.c_str());
    }

    running_.store(false);
    if (com_ok) CoUninitialize();
    log("ThreadMain 退出前");
    signal_stopped();
    log("ThreadMain 已退出");
}
