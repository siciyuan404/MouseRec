#include "recorder.h"
#include <codecapi.h>
#include <strmif.h>     // ICodecAPI
#include <cstdio>
#include <cstring>
#include <cwchar>

Recorder::~Recorder() {
    Shutdown();
}

bool Recorder::Init(const wchar_t* base_path, UINT width, UINT height,
                    UINT fps_num, UINT fps_den, DWORD avg_bitrate,
                    const AudioParams& audio) {
    base_path_ = base_path;
    fps_num_ = fps_num;
    fps_den_ = fps_den;
    bitrate_ = avg_bitrate;
    segment_seq_ = 0;
    segments_.clear();
    audio_params_ = audio;
    return OpenSegment(width, height);
}

std::wstring SegmentPath(const std::wstring& base_path, int seq) {
    wchar_t buf[32];
    swprintf_s(buf, L".part%04d.mp4", seq);
    return base_path + buf;
}

bool Recorder::OpenSegment(UINT width, UINT height) {
    cur_w_ = width;
    cur_h_ = height;
    seg_start_pts_ = 0;
    seg_last_pts_ = 0;
    seg_audio_start_pts_ = 0;
    seg_audio_last_pts_ = 0;
    has_frame_ = false;
    has_audio_ = false;
    force_keyframe_ = true;  // 每段首帧必为关键帧
    ResetAudioAccum();

    std::wstring seg_path = SegmentPath(base_path_, segment_seq_);
    printf("[rec] 开段 %d: %ux%u -> %ls\n", segment_seq_, width, height, seg_path.c_str());

    // 输出类型: H.264 High
    Microsoft::WRL::ComPtr<IMFMediaType> out_type;
    MFCreateMediaType(&out_type);
    out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    out_type->SetUINT32(MF_MT_AVG_BITRATE, bitrate_);
    out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    out_type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    MFSetAttributeSize(out_type.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(out_type.Get(), MF_MT_FRAME_RATE, fps_num_, fps_den_);
    MFSetAttributeRatio(out_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    Microsoft::WRL::ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 2);
    attrs->SetUINT32(MF_LOW_LATENCY, 1);

    HRESULT hr = MFCreateSinkWriterFromURL(seg_path.c_str(), nullptr, attrs.Get(), &writer_);
    if (FAILED(hr)) {
        fprintf(stderr, "[rec] MFCreateSinkWriterFromURL 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    hr = writer_->AddStream(out_type.Get(), &video_stream_index_);
    if (FAILED(hr)) { fprintf(stderr, "[rec] AddStream(video) 失败\n"); return false; }

    // 输入类型: RGB32
    Microsoft::WRL::ComPtr<IMFMediaType> in_type;
    MFCreateMediaType(&in_type);
    in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(in_type.Get(), MF_MT_FRAME_RATE, fps_num_, fps_den_);
    MFSetAttributeRatio(in_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = writer_->SetInputMediaType(video_stream_index_, in_type.Get(), nullptr);
    if (FAILED(hr)) { fprintf(stderr, "[rec] SetInputMediaType(video) 失败\n"); return false; }

    // 编码器参数: GOP 限制
    Microsoft::WRL::ComPtr<IMFTransform> encoder;
    hr = writer_->GetServiceForStream(video_stream_index_, GUID_NULL, IID_PPV_ARGS(&encoder));
    if (SUCCEEDED(hr) && encoder) {
        Microsoft::WRL::ComPtr<ICodecAPI> codec_api;
        encoder.Get()->QueryInterface(IID_PPV_ARGS(&codec_api));
        if (codec_api) {
            VARIANT var{};
            var.vt = VT_UI4;
            var.ulVal = fps_num_;  // GOP = 1 秒
            codec_api->SetValue(&CODECAPI_AVEncMPVGOPSizeMax, &var);
        }
    }

    // ===== 音频流(可选) =====
    audio_stream_index_ = 0;
    if (audio_params_.enabled && audio_params_.sample_rate > 0 && audio_params_.channels > 0) {
        Microsoft::WRL::ComPtr<IMFMediaType> audio_out;
        MFCreateMediaType(&audio_out);
        audio_out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audio_out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        audio_out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audio_params_.channels);
        audio_out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_params_.sample_rate);
        audio_out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, audio_params_.avg_bitrate / 8);
        audio_out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);  // AAC 编码后输出位深
        hr = writer_->AddStream(audio_out.Get(), &audio_stream_index_);
        if (FAILED(hr)) {
            fprintf(stderr, "[rec] AddStream(audio) 失败: 0x%08lX\n", (unsigned long)hr);
            audio_stream_index_ = 0;
        } else {
            // 输入类型: FLOAT32 PCM(WASAPI 输出) 或 PCM16
            Microsoft::WRL::ComPtr<IMFMediaType> audio_in;
            MFCreateMediaType(&audio_in);
            audio_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            GUID sub = (audio_params_.bits_per_sample == 32)
                       ? MFAudioFormat_Float : MFAudioFormat_PCM;
            audio_in->SetGUID(MF_MT_SUBTYPE, sub);
            audio_in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audio_params_.channels);
            audio_in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_params_.sample_rate);
            audio_in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, audio_params_.bits_per_sample);
            audio_in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,
                                audio_params_.channels * audio_params_.bits_per_sample / 8);
            audio_in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                                audio_params_.sample_rate * audio_params_.channels *
                                audio_params_.bits_per_sample / 8);
            audio_in->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
            hr = writer_->SetInputMediaType(audio_stream_index_, audio_in.Get(), nullptr);
            if (FAILED(hr)) {
                fprintf(stderr, "[rec] SetInputMediaType(audio) 失败: 0x%08lX\n", (unsigned long)hr);
                audio_stream_index_ = 0;
            }
        }
    }

    hr = writer_->BeginWriting();
    if (FAILED(hr)) { fprintf(stderr, "[rec] BeginWriting 失败\n"); return false; }

    writer_active_ = true;
    return true;
}

void Recorder::CloseSegment() {
    if (!writer_active_) return;
    // 刷新音频累积缓冲(丢弃不足 1024 samples 的尾部, 简化处理)
    FlushAudioAccum();
    writer_->Finalize();
    // 记录段信息(用视频时长为准; 音频时长接近)
    Segment seg;
    seg.path = SegmentPath(base_path_, segment_seq_);
    seg.width = cur_w_;
    seg.height = cur_h_;
    seg.duration_100ns = has_frame_ ? (seg_last_pts_ - seg_start_pts_) : 0;
    segments_.push_back(seg);
    writer_.Reset();
    writer_active_ = false;
    ++segment_seq_;
}

void Recorder::SwitchOutput(UINT width, UINT height) {
    if (width == cur_w_ && height == cur_h_) return;  // 尺寸相同不切换
    CloseSegment();
    OpenSegment(width, height);
}

bool Recorder::WriteFrame(const BYTE* bgra_data, UINT src_stride, UINT width, UINT height,
                          LONGLONG pts_100ns, LONGLONG duration_100ns) {
    if (!writer_active_) return false;

    if (!has_frame_) seg_start_pts_ = pts_100ns;
    seg_last_pts_ = pts_100ns + duration_100ns;
    has_frame_ = true;

    Microsoft::WRL::ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;

    DWORD dst_stride = width * 4;
    DWORD buf_size   = dst_stride * height;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(buf_size, &buffer))) return false;

    BYTE* dst = nullptr;
    DWORD max_len = 0, cur_len = 0;
    if (FAILED(buffer->Lock(&dst, &max_len, &cur_len))) return false;

    // RGB32 bottom-up: 翻转行序
    for (UINT y = 0; y < height; ++y) {
        memcpy(dst + y * dst_stride,
               bgra_data + (height - 1 - y) * src_stride,
               dst_stride);
    }
    buffer->Unlock();
    buffer->SetCurrentLength(buf_size);

    sample->AddBuffer(buffer.Get());
    // 段内 PTS 从 0 开始, 保证每段独立可播放
    LONGLONG local_pts = pts_100ns - seg_start_pts_;
    sample->SetSampleTime(local_pts);
    sample->SetSampleDuration(duration_100ns);

    if (force_keyframe_) {
        sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
        force_keyframe_ = false;
    }

    HRESULT hr = writer_->WriteSample(video_stream_index_, sample.Get());
    if (FAILED(hr)) {
        fprintf(stderr, "[rec] WriteSample(video) 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    return true;
}

void Recorder::ResetAudioAccum() {
    audio_accum_.clear();
    audio_accum_frames_ = 0;
    audio_accum_base_pts_ = 0;
}

bool Recorder::FlushAudioAccum() {
    if (audio_stream_index_ == 0) return false;
    while (audio_accum_frames_ >= AAC_FRAME_SAMPLES) {
        UINT32 frame_bytes = audio_params_.channels * audio_params_.bits_per_sample / 8;
        DWORD bytes = AAC_FRAME_SAMPLES * frame_bytes;

        Microsoft::WRL::ComPtr<IMFSample> sample;
        if (FAILED(MFCreateSample(&sample))) return false;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(MFCreateMemoryBuffer(bytes, &buffer))) return false;

        BYTE* dst = nullptr;
        DWORD max_len = 0, cur_len = 0;
        if (FAILED(buffer->Lock(&dst, &max_len, &cur_len))) return false;
        memcpy(dst, audio_accum_.data(), bytes);
        buffer->Unlock();
        buffer->SetCurrentLength(bytes);
        sample->AddBuffer(buffer.Get());

        sample->SetSampleTime(audio_accum_base_pts_);
        // AAC 帧时长 = 1024 / sample_rate * 10^7 (100ns)
        LONGLONG dur = (LONGLONG)AAC_FRAME_SAMPLES * 10000000LL / audio_params_.sample_rate;
        sample->SetSampleDuration(dur);

        HRESULT hr = writer_->WriteSample(audio_stream_index_, sample.Get());
        if (FAILED(hr)) {
            fprintf(stderr, "[rec] WriteSample(audio) 失败: 0x%08lX\n", (unsigned long)hr);
            return false;
        }

        // 移除已写的 1024 帧, 保留剩余
        audio_accum_.erase(audio_accum_.begin(), audio_accum_.begin() + bytes);
        audio_accum_frames_ -= AAC_FRAME_SAMPLES;
        audio_accum_base_pts_ += dur;
    }
    return true;
}

bool Recorder::WriteAudio(const BYTE* pcm, UINT32 frames,
                          LONGLONG pts_100ns, LONGLONG dur_100ns) {
    if (!writer_active_ || audio_stream_index_ == 0) return false;

    if (!has_audio_) {
        seg_audio_start_pts_ = pts_100ns;
        has_audio_ = true;
    }
    seg_audio_last_pts_ = pts_100ns + dur_100ns;

    // 段内局部 PTS
    LONGLONG local_pts = pts_100ns - seg_audio_start_pts_;

    // 如果累积缓冲为空, 以本次首帧 PTS 为基准
    if (audio_accum_frames_ == 0) {
        audio_accum_base_pts_ = local_pts;
    }

    UINT32 frame_bytes = audio_params_.channels * audio_params_.bits_per_sample / 8;
    DWORD bytes = frames * frame_bytes;
    size_t old = audio_accum_.size();
    audio_accum_.resize(old + bytes);
    memcpy(audio_accum_.data() + old, pcm, bytes);
    audio_accum_frames_ += frames;

    // 凑满 1024 samples 写出
    FlushAudioAccum();
    return true;
}

bool Recorder::Finalize() {
    if (!writer_active_) return false;
    CloseSegment();
    printf("[rec] 共 %zu 段, 开始合并...\n", segments_.size());

    // 合并所有段到最终文件, 统一缩放到最大尺寸(通常是全屏)
    // 这里用第一段的尺寸作为目标(第一段通常是录制开始的尺寸)
    // 实际由 main.cpp 保证第一段是全屏或用最大档位
    if (segments_.size() == 1) {
        // 只有一段, 直接重命名
        if (MoveFileExW(segments_[0].path.c_str(), base_path_.c_str(),
                        MOVEFILE_REPLACE_EXISTING)) {
            printf("[rec] 单段, 直接输出 -> %ls\n", base_path_.c_str());
            segments_.clear();
            return true;
        }
    }

    // 多段: 用 Merger 合并, 目标尺寸取所有段中最大的
    UINT dst_w = 0, dst_h = 0;
    for (const auto& s : segments_) {
        if (s.width > dst_w) dst_w = s.width;
        if (s.height > dst_h) dst_h = s.height;
    }
    bool ok = Merger::Merge(segments_, base_path_.c_str(), dst_w, dst_h,
                             fps_num_, fps_den_, bitrate_,
                             true /* delete_temp */,
                             audio_params_.enabled,
                             audio_params_.sample_rate,
                             audio_params_.channels,
                             audio_params_.avg_bitrate);
    if (ok) segments_.clear();
    return ok;
}

void Recorder::Shutdown() {
    if (writer_active_) {
        // 异常退出, 不合并, 保留临时文件
        writer_.Reset();
        writer_active_ = false;
    }
}

// ===== Merger 实现 (放在 recorder.cpp 中编译, 避免 mfreadwrite.h 头文件问题) =====
// 合并流程:
//   1. 创建 Sink Writer (dst_w x dst_h, H.264) [+ 音频流]
//   2. 对每个 segment:
//      a. 创建 Source Reader, 配置视频输出为 dst_w x dst_h RGB32
//         (MF 会自动插入 Video Processor MFT 做缩放)
//         音频流(如启用)输出为统一 AAC, MF 自动插入 Resampler
//      b. 循环 ReadSample(视频/音频), 时间戳加上累计偏移, 写入 Sink Writer
//      c. 累计偏移 += 段时长
//   3. Finalize Sink Writer
//   4. 删除临时文件
bool Merger::Merge(const std::vector<Segment>& segments,
                   const wchar_t* output_path,
                   UINT dst_w, UINT dst_h,
                   UINT fps_num, UINT fps_den, DWORD avg_bitrate,
                   bool delete_temp_files,
                   bool audio_enabled,
                   UINT32 audio_sample_rate,
                   UINT32 audio_channels,
                   DWORD audio_bitrate) {
    if (segments.empty()) {
        fprintf(stderr, "[merge] 无分段可合并\n");
        return false;
    }

    HRESULT hr;
    // 1. 创建 Sink Writer (统一输出尺寸)
    Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
    DWORD video_stream = 0;
    DWORD audio_stream = 0;

    {
        Microsoft::WRL::ComPtr<IMFMediaType> out_type;
        MFCreateMediaType(&out_type);
        out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out_type->SetUINT32(MF_MT_AVG_BITRATE, avg_bitrate);
        out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        out_type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(out_type.Get(), MF_MT_FRAME_SIZE, dst_w, dst_h);
        MFSetAttributeRatio(out_type.Get(), MF_MT_FRAME_RATE, fps_num, fps_den);
        MFSetAttributeRatio(out_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        hr = MFCreateSinkWriterFromURL(output_path, nullptr, nullptr, &writer);
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] 创建 SinkWriter 失败: 0x%08lX\n", (unsigned long)hr);
            return false;
        }
        hr = writer->AddStream(out_type.Get(), &video_stream);
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] AddStream(video) 失败: 0x%08lX\n", (unsigned long)hr);
            return false;
        }

        // 输入类型: RGB32 (与录制时一致), 尺寸为统一输出尺寸
        Microsoft::WRL::ComPtr<IMFMediaType> in_type;
        MFCreateMediaType(&in_type);
        in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE, dst_w, dst_h);
        MFSetAttributeRatio(in_type.Get(), MF_MT_FRAME_RATE, fps_num, fps_den);
        MFSetAttributeRatio(in_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        hr = writer->SetInputMediaType(video_stream, in_type.Get(), nullptr);
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] SetInputMediaType(video) 失败: 0x%08lX\n", (unsigned long)hr);
            return false;
        }

        // 音频流(输出 AAC)
        if (audio_enabled && audio_sample_rate > 0 && audio_channels > 0) {
            Microsoft::WRL::ComPtr<IMFMediaType> audio_out;
            MFCreateMediaType(&audio_out);
            audio_out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audio_out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            audio_out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audio_channels);
            audio_out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_sample_rate);
            audio_out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, audio_bitrate / 8);
            audio_out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            hr = writer->AddStream(audio_out.Get(), &audio_stream);
            if (FAILED(hr)) {
                fprintf(stderr, "[merge] AddStream(audio) 失败: 0x%08lX\n", (unsigned long)hr);
                audio_enabled = false;
            } else {
                // 输入: FLOAT32 PCM(MF 会自动从段文件原格式转换)
                Microsoft::WRL::ComPtr<IMFMediaType> audio_in;
                MFCreateMediaType(&audio_in);
                audio_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                audio_in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
                audio_in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audio_channels);
                audio_in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_sample_rate);
                audio_in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
                audio_in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, audio_channels * 4);
                audio_in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                                    audio_sample_rate * audio_channels * 4);
                hr = writer->SetInputMediaType(audio_stream, audio_in.Get(), nullptr);
                if (FAILED(hr)) {
                    fprintf(stderr, "[merge] SetInputMediaType(audio) 失败: 0x%08lX\n", (unsigned long)hr);
                    audio_enabled = false;
                }
            }
        }

        hr = writer->BeginWriting();
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] BeginWriting 失败: 0x%08lX\n", (unsigned long)hr);
            return false;
        }
    }

    printf("[merge] 输出 %ux%u, 共 %zu 段, 音频=%d\n",
           dst_w, dst_h, segments.size(), audio_enabled ? 1 : 0);

    // 2. 逐段读取并写入, 时间戳连续累加
    LONGLONG video_ts_offset = 0;
    LONGLONG audio_ts_offset = 0;

    for (size_t i = 0; i < segments.size(); ++i) {
        const Segment& seg = segments[i];
        printf("[merge] 处理段 %zu: %ls %ux%u 时长%.2fs\n",
               i, seg.path.c_str(), seg.width, seg.height,
               seg.duration_100ns / 10'000'000.0);

        // 创建 Source Reader, 启用视频处理器自动缩放
        Microsoft::WRL::ComPtr<IMFSourceReader> reader;
        Microsoft::WRL::ComPtr<IMFAttributes> attrs;
        MFCreateAttributes(&attrs, 1);
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        hr = MFCreateSourceReaderFromURL(seg.path.c_str(), attrs.Get(), &reader);
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] 创建 SourceReader 失败 (段 %zu): 0x%08lX\n", i, (unsigned long)hr);
            writer->Finalize();
            return false;
        }

        // 配置视频输出: RGB32, 统一尺寸 (MF 自动缩放)
        Microsoft::WRL::ComPtr<IMFMediaType> read_type;
        MFCreateMediaType(&read_type);
        read_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        read_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(read_type.Get(), MF_MT_FRAME_SIZE, dst_w, dst_h);
        hr = reader->SetCurrentMediaType(
            (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, read_type.Get());
        if (FAILED(hr)) {
            fprintf(stderr, "[merge] SetCurrentMediaType(video) 失败 (段 %zu): 0x%08lX\n", i, (unsigned long)hr);
            writer->Finalize();
            return false;
        }

        // 配置音频输出(如启用): FLOAT32, 统一采样率/声道
        bool seg_has_audio = false;
        if (audio_enabled) {
            // 先检查段文件是否含音频流
            Microsoft::WRL::ComPtr<IMFMediaType> native_type;
            hr = reader->GetNativeMediaType(
                (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native_type);
            if (SUCCEEDED(hr) && native_type) {
                Microsoft::WRL::ComPtr<IMFMediaType> audio_read;
                MFCreateMediaType(&audio_read);
                audio_read->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                audio_read->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
                audio_read->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audio_channels);
                audio_read->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_sample_rate);
                audio_read->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
                audio_read->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, audio_channels * 4);
                hr = reader->SetCurrentMediaType(
                    (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, audio_read.Get());
                if (SUCCEEDED(hr)) {
                    seg_has_audio = true;
                } else {
                    fprintf(stderr, "[merge] 段 %zu 无音频流或设置类型失败: 0x%08lX\n", i, (unsigned long)hr);
                }
            } else {
                fprintf(stderr, "[merge] 段 %zu 无音频流\n", i);
            }
        }

        // 循环读取视频流直到 EOF, 再读取音频流
        // 为避免交错读取的复杂性, 先把视频读完, 再读音频
        // (段内时间戳都是从 0 开始, 加 offset 即可)

        // ---- 视频 ----
        LONGLONG seg_video_duration = 0;
        while (true) {
            DWORD flags = 0;
            Microsoft::WRL::ComPtr<IMFSample> sample;
            hr = reader->ReadSample(
                (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                0, nullptr, &flags, nullptr, &sample);
            if (FAILED(hr)) {
                fprintf(stderr, "[merge] ReadSample(video) 失败 (段 %zu): 0x%08lX\n", i, (unsigned long)hr);
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;

            if (sample) {
                LONGLONG pts = 0, dur = 0;
                sample->GetSampleTime(&pts);
                sample->GetSampleDuration(&dur);
                sample->SetSampleTime(pts + video_ts_offset);
                sample->SetSampleDuration(dur);
                hr = writer->WriteSample(video_stream, sample.Get());
                if (FAILED(hr)) {
                    fprintf(stderr, "[merge] WriteSample(video) 失败: 0x%08lX\n", (unsigned long)hr);
                }
                seg_video_duration = pts + dur;
            }
        }

        // ---- 音频 ----
        LONGLONG seg_audio_duration = 0;
        if (seg_has_audio) {
            while (true) {
                DWORD flags = 0;
                Microsoft::WRL::ComPtr<IMFSample> sample;
                hr = reader->ReadSample(
                    (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM,
                    0, nullptr, &flags, nullptr, &sample);
                if (FAILED(hr)) {
                    fprintf(stderr, "[merge] ReadSample(audio) 失败 (段 %zu): 0x%08lX\n", i, (unsigned long)hr);
                    break;
                }
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;

                if (sample) {
                    LONGLONG pts = 0, dur = 0;
                    sample->GetSampleTime(&pts);
                    sample->GetSampleDuration(&dur);
                    sample->SetSampleTime(pts + audio_ts_offset);
                    sample->SetSampleDuration(dur);
                    hr = writer->WriteSample(audio_stream, sample.Get());
                    if (FAILED(hr)) {
                        fprintf(stderr, "[merge] WriteSample(audio) 失败: 0x%08lX\n", (unsigned long)hr);
                    }
                    seg_audio_duration = pts + dur;
                }
            }
        }

        // 视频和音频 offset 都按各自段时长推进(段内从 0 开始)
        video_ts_offset += seg_video_duration;
        audio_ts_offset += seg_audio_duration;
        printf("[merge] 段 %zu 完成, 视频累计 %.2fs, 音频累计 %.2fs\n",
               i, video_ts_offset / 10'000'000.0, audio_ts_offset / 10'000'000.0);
    }

    // 3. Finalize
    hr = writer->Finalize();
    if (FAILED(hr)) {
        fprintf(stderr, "[merge] Finalize 失败: 0x%08lX\n", (unsigned long)hr);
        return false;
    }
    printf("[merge] 合并完成 -> %ls (视频 %.2fs, 音频 %.2fs)\n",
           output_path, video_ts_offset / 10'000'000.0, audio_ts_offset / 10'000'000.0);

    // 4. 删除临时文件
    if (delete_temp_files) {
        for (const auto& seg : segments) {
            DeleteFileW(seg.path.c_str());
        }
    }
    return true;
}
