#pragma once
#include <windows.h>
#include <string>
#include <vector>

// 录制分段信息: 一个临时 MP4 文件 + 它的分辨率和时长
struct Segment {
    std::wstring path;          // 临时文件路径
    UINT         width  = 0;
    UINT         height = 0;
    LONGLONG     duration_100ns = 0;  // 段时长(用于合并时时间戳偏移)
};

// 合并多个 MP4 分段为一个统一尺寸的 MP4。
// 各段尺寸可能不同, 合并时用 MF 视频处理器自动缩放到 dst_w x dst_h。
// 时间戳连续累加, 保证播放流畅。
// 若 audio_enabled=true, 同时合并音频流(AAC)。
class Merger {
public:
    static bool Merge(const std::vector<Segment>& segments,
                      const wchar_t* output_path,
                      UINT dst_w, UINT dst_h,
                      UINT fps_num, UINT fps_den, DWORD avg_bitrate,
                      bool delete_temp_files = true,
                      bool audio_enabled = false,
                      UINT32 audio_sample_rate = 0,
                      UINT32 audio_channels = 0,
                      DWORD audio_bitrate = 192000);
};
