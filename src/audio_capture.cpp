#include "audio_capture.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

AudioCapture::~AudioCapture() {
    Shutdown();
}

bool AudioCapture::Init(UINT target_buffer_ms) {
    HRESULT hr;

    // 1. 获取默认渲染端点
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(&enumerator_));
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] CoCreateInstance(MMDeviceEnumerator) 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    hr = enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &device_);
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] GetDefaultAudioEndpoint 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 2. 激活 IAudioClient
    hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void**>(audio_client_.GetAddressOf()));
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] Activate(IAudioClient) 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 3. 获取混合格式(WASAPI Loopback 必须用 mix format)
    WAVEFORMATEX* raw_fmt = nullptr;
    hr = audio_client_->GetMixFormat(&raw_fmt);
    if (FAILED(hr) || !raw_fmt) {
        fprintf(stderr, "[audio] GetMixFormat 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    // 拷贝一份自管理(CoTaskMemAlloc 分配)
    format_ = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
    if (!format_) { CoTaskMemFree(raw_fmt); return false; }
    *format_ = *raw_fmt;
    // 记录关键参数(只支持标准 PCM: IEEE_FLOAT 或 PCM 16bit)
    sample_rate_      = format_->nSamplesPerSec;
    channels_         = format_->nChannels;
    bytes_per_sample_ = format_->wBitsPerSample / 8;
    frame_bytes_      = format_->nBlockAlign;
    CoTaskMemFree(raw_fmt);

    // 仅支持 FLOAT32 和 PCM16; 若 mix format 是 EXTENSIBLE, 检查子类型
    bool fmt_ok = false;
    if (format_->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        fmt_ok = (bytes_per_sample_ == 4);
    } else if (format_->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format_);
        if (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT && bytes_per_sample_ == 4) {
            fmt_ok = true;
            // 简化: 后续按 FLOAT32 处理
        } else if (ext->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) {
            fmt_ok = true;  // PCM 任意位深也接受, 但我们假设主循环按 wBitsPerSample 处理
        }
    } else if (format_->wFormatTag == WAVE_FORMAT_PCM) {
        fmt_ok = true;
    }
    if (!fmt_ok) {
        fprintf(stderr, "[audio] 不支持的格式 tag=0x%04X bits=%u\n",
                format_->wFormatTag, format_->wBitsPerSample);
        return false;
    }

    printf("[audio] 格式: %uHz %uch %ubits tag=0x%04X\n",
           sample_rate_, channels_, format_->wBitsPerSample, format_->wFormatTag);

    // 4. Initialize: LOOPBACK + EVENTCALLBACK
    // 缓冲区按 target_buffer_ms 折算(单位 100ns)
    REFERENCE_TIME buffer_duration = (REFERENCE_TIME)target_buffer_ms * 10000;
    hr = audio_client_->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        buffer_duration, 0, format_, nullptr);
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] Initialize 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 5. 创建事件 + 注册
    capture_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    shutdown_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!capture_event_ || !shutdown_event_) {
        fprintf(stderr, "[audio] CreateEvent 失败\n");
        return false;
    }
    hr = audio_client_->SetEventHandle(capture_event_);
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] SetEventHandle 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 6. 获取 IAudioCaptureClient
    hr = audio_client_->GetService(IID_PPV_ARGS(&capture_client_));
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] GetService(IAudioCaptureClient) 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }

    // 7. 启动采集 + 线程
    hr = audio_client_->Start();
    if (FAILED(hr)) {
        fprintf(stderr, "[audio] Start 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    running_ = true;
    thread_ = CreateThread(nullptr, 0, &AudioCapture::CaptureThreadProc, this, 0, nullptr);
    if (!thread_) {
        running_ = false;
        audio_client_->Stop();
        fprintf(stderr, "[audio] CreateThread 失败\n");
        return false;
    }
    return true;
}

DWORD WINAPI AudioCapture::CaptureThreadProc(LPVOID ctx) {
    reinterpret_cast<AudioCapture*>(ctx)->CaptureLoop();
    return 0;
}

void AudioCapture::CaptureLoop() {
    // 采集线程 COM 初始化(MTA, 与创建方线程一致)
    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_ok = SUCCEEDED(com_hr);

    HANDLE waits[2] = { capture_event_, shutdown_event_ };
    while (running_.load()) {
        DWORD ev = WaitForMultipleObjects(2, waits, FALSE, 200);
        if (ev == WAIT_OBJECT_0 + 1) break;  // shutdown
        if (ev != WAIT_OBJECT_0) {
            // 超时: 检查 running_ 状态后继续
            continue;
        }

        UINT32 packet_len = 0;
        HRESULT hr = capture_client_->GetNextPacketSize(&packet_len);
        if (FAILED(hr)) {
            fprintf(stderr, "[audio] GetNextPacketSize 失败: 0x%08lX\n", (unsigned long)hr);
            break;
        }

        while (packet_len > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = capture_client_->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                fprintf(stderr, "[audio] GetBuffer 失败: 0x%08lX\n", (unsigned long)hr);
                break;
            }

            // flags 含 AUDCLNT_BUFFERFLAGS_SILENT 时数据为静音, 但仍按 0 填充保证时长连续
            UINT32 bytes = frames * frame_bytes_;
            {
                std::lock_guard<std::mutex> lk(buf_mutex_);
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    // 追加静音(零)以维持时间连续
                    size_t old = buffer_.size();
                    buffer_.resize(old + bytes, 0);
                } else {
                    size_t old = buffer_.size();
                    buffer_.resize(old + bytes);
                    memcpy(buffer_.data() + old, data, bytes);
                }
            }

            hr = capture_client_->ReleaseBuffer(frames);
            if (FAILED(hr)) {
                fprintf(stderr, "[audio] ReleaseBuffer 失败: 0x%08lX\n", (unsigned long)hr);
                break;
            }
            hr = capture_client_->GetNextPacketSize(&packet_len);
            if (FAILED(hr)) break;
        }
    }

    if (com_ok) CoUninitialize();
}

UINT32 AudioCapture::ReadAvailable(BYTE** out, UINT32* frames) {
    std::lock_guard<std::mutex> lk(buf_mutex_);
    // 清空上次返回的 pending_(此时调用方已用完)
    pending_.clear();
    if (buffer_.empty()) {
        *out = nullptr;
        if (frames) *frames = 0;
        return 0;
    }
    // 把 buffer_ 移到 pending_, 调用方拿到 pending_ 的稳定指针
    pending_.swap(buffer_);
    UINT32 bytes = (UINT32)pending_.size();
    *out = pending_.data();
    if (frames) *frames = bytes / frame_bytes_;
    return bytes;
}

void AudioCapture::Shutdown() {
    if (!running_.load() && !thread_) {
        // 已关闭, 但仍释放资源
    } else {
        running_ = false;
        if (shutdown_event_) SetEvent(shutdown_event_);
        if (thread_) {
            WaitForSingleObject(thread_, 2000);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (audio_client_) audio_client_->Stop();
    }

    if (capture_event_) { CloseHandle(capture_event_); capture_event_ = nullptr; }
    if (shutdown_event_) { CloseHandle(shutdown_event_); shutdown_event_ = nullptr; }

    capture_client_.Reset();
    audio_client_.Reset();
    device_.Reset();
    enumerator_.Reset();

    if (format_) { CoTaskMemFree(format_); format_ = nullptr; }

    std::lock_guard<std::mutex> lk(buf_mutex_);
    std::vector<BYTE> empty;
    buffer_.swap(empty);
    pending_.swap(empty);
}
