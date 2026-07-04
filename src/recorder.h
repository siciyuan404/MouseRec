#pragma once
#include <windows.h>
// Workaround: MSVC 14.44 与 Windows SDK 10.0.26100 的 MIDL 前向声明
// (typedef interface XXX XXX;) 不兼容, 导致 IMFAttributes 等类型未声明。
// 在 include MF 头文件之前手动前向声明, 绕过此问题。
struct IMFAttributes;
struct IMFMediaSource;
struct IMFMediaSink;
struct IMFSourceReader;
struct IMFSinkWriter;
struct IMFSourceReaderEx;
struct IMFSinkWriterEx;
struct IMFReadWriteClassFactory;
struct IMFSinkWriterEncoderConfig;
struct IMFSourceReaderCallback;
struct IMFSourceReaderCallback2;
#include <mfapi.h>
#include <mfreadwrite.h>
#include <string>
#include <vector>
#include <wrl/client.h>
#include "merger.h"

// 音频参数
struct AudioParams {
    UINT32 sample_rate  = 0;
    UINT32 channels     = 0;
    UINT32 bits_per_sample = 32;   // FLOAT32 = 32 bits
    DWORD  avg_bitrate  = 192000;  // AAC 192 kbps
    bool   enabled      = false;
};

// 用 Media Foundation Sink Writer 把 BGRA32 帧编码为 H.264 + MP4。
// 支持分段录制: 切换输出尺寸时关闭当前段, 开新临时文件。
// 所有段在 Finalize 时由 Merger 合并为统一尺寸的最终文件。
class Recorder {
public:
    Recorder() = default;
    ~Recorder();

    // 初始化第一段。base_path 是最终输出路径(如 "output.mp4"),
    // 临时段文件命名为 base_path + ".partNNNN.mp4"。
    // audio 参数为可选, 若 enabled=true 则同时录制 AAC 音频流。
    bool Init(const wchar_t* base_path, UINT width, UINT height,
              UINT fps_num, UINT fps_den, DWORD avg_bitrate,
              const AudioParams& audio = AudioParams{});

    // 切换输出尺寸: 关闭当前段, 用新尺寸开新段。
    // 如果尺寸和当前相同则不切换。
    void SwitchOutput(UINT width, UINT height);

    // 写入一帧 BGRA。
    bool WriteFrame(const BYTE* bgra_data, UINT src_stride, UINT width, UINT height,
                    LONGLONG pts_100ns, LONGLONG duration_100ns);

    // 写入音频 PCM 数据(FLOAT32 或 PCM16, 由 AudioParams.bits_per_sample 决定)。
    // frames = 采样数(单声道计数)。pts_100ns / dur_100ns 为绝对时间戳。
    // 内部会按 AAC 帧大小(1024 samples)累积凑齐后写 Sample。
    bool WriteAudio(const BYTE* pcm, UINT32 frames,
                    LONGLONG pts_100ns, LONGLONG dur_100ns);

    // 标记下一帧为关键帧(IDR), 用于档位切换消除 P 帧预测残影。
    void ForceKeyFrame() { force_keyframe_ = true; }

    // 结束录制: Finalize 当前段, 合并所有段为最终文件。
    bool Finalize();

    void Shutdown();

    const std::vector<Segment>& Segments() const { return segments_; }

private:
    bool OpenSegment(UINT width, UINT height);
    void CloseSegment();

    std::wstring base_path_;     // 最终输出路径
    UINT fps_num_ = 0, fps_den_ = 0;
    DWORD bitrate_ = 0;
    int  segment_seq_ = 0;       // 段序号

    Microsoft::WRL::ComPtr<IMFSinkWriter> writer_;
    DWORD video_stream_index_ = 0;
    DWORD audio_stream_index_ = 0;   // 0 = 无音频; 否则为 SinkWriter 分配的流索引
    bool  writer_active_ = false;

    UINT  cur_w_ = 0, cur_h_ = 0;
    LONGLONG seg_start_pts_ = 0;   // 当前段第一帧 PTS, 用于算段时长
    LONGLONG seg_last_pts_  = 0;   // 当前段最后一帧 PTS
    LONGLONG seg_audio_start_pts_ = 0;  // 当前段第一个音频样本 PTS
    LONGLONG seg_audio_last_pts_  = 0;  // 当前段最后一个音频样本 PTS
    bool  has_frame_ = false;
    bool  has_audio_ = false;

    bool force_keyframe_ = false;
    std::vector<Segment> segments_;  // 已关闭的段(不含当前活动段)

    // 音频配置
    AudioParams audio_params_;

    // AAC 帧累积缓冲: 凑满 1024 samples 才写一个 Sample
    std::vector<BYTE> audio_accum_;     // 累积的 PCM 字节
    UINT32 audio_accum_frames_ = 0;     // 累积的帧数
    LONGLONG audio_accum_base_pts_ = 0; // 累积缓冲首帧 PTS(段内局部)
    static constexpr UINT32 AAC_FRAME_SAMPLES = 1024;

    bool FlushAudioAccum();  // 凑满 1024 samples 写一个 Sample
    void ResetAudioAccum();
};
