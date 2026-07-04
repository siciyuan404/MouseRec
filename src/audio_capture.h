#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <vector>
#include <mutex>
#include <atomic>

// 用 WASAPI Loopback 采集系统默认渲染端点的音频。
// 启动后内部线程持续读取 PCM 数据到 ringbuffer, 主线程通过 ReadAvailable 拉取。
// 输出格式通常为 FLOAT32 PCM, 采样率/声道数由系统决定。
class AudioCapture {
public:
    AudioCapture() = default;
    ~AudioCapture();

    // 初始化并启动采集线程。target_buffer_ms 为内部缓冲目标(毫秒)。
    bool Init(UINT target_buffer_ms = 100);

    // 停止采集线程并释放资源。
    void Shutdown();

    // 取走已采集的 PCM 数据。
    // 返回值: 字节数; *out 指向内部缓冲(下次调用前必须用完或拷走)。
    // frames 输出本次返回的帧数(采样数)。
    UINT32 ReadAvailable(BYTE** out, UINT32* frames);

    UINT32 SampleRate() const { return sample_rate_; }
    UINT32 Channels()   const { return channels_; }
    UINT32 BytesPerSample() const { return bytes_per_sample_; }
    UINT32 FrameBytes() const { return frame_bytes_; }
    // WAVEFORMATEX 指针(生命周期与 AudioCapture 一致)
    const WAVEFORMATEX* Format() const { return format_; }

    bool IsRunning() const { return running_.load(); }

private:
    static DWORD WINAPI CaptureThreadProc(LPVOID ctx);
    void CaptureLoop();

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<IMMDevice>           device_;
    Microsoft::WRL::ComPtr<IAudioClient>        audio_client_;
    Microsoft::WRL::ComPtr<IAudioCaptureClient> capture_client_;
    HANDLE capture_event_ = nullptr;
    HANDLE shutdown_event_ = nullptr;
    HANDLE thread_ = nullptr;
    std::atomic<bool> running_{ false };

    WAVEFORMATEX* format_ = nullptr;  // CoTaskMemAlloc 分配, 析构时 CoTaskMemFree
    UINT32 sample_rate_     = 0;
    UINT32 channels_        = 0;
    UINT32 bytes_per_sample_ = 0;  // 每个采样字节数(如 FLOAT32=4)
    UINT32 frame_bytes_     = 0;   // 一帧(所有声道)字节数

    // 简单 ringbuffer: 一段连续字节, 采集线程追加, 主线程整段取走。
    std::mutex buf_mutex_;
    std::vector<BYTE> buffer_;      // 采集线程持续追加
    std::vector<BYTE> pending_;     // 上次 ReadAvailable 返回的数据, 下次调用时清空
};
