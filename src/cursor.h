#pragma once
#include <windows.h>

// 在 BGRA32 帧上合成系统鼠标光标。
// 内部用一个 32bpp top-down DIB section 作为绘制目标,与 DXGI 帧的字节序、行序一致。
// 光标绘制走 GDI DrawIconEx,自动处理 32-bit alpha 光标的混合。
class CursorCompositor {
public:
    CursorCompositor() = default;
    ~CursorCompositor();

    CursorCompositor(const CursorCompositor&)            = delete;
    CursorCompositor& operator=(const CursorCompositor&) = delete;

    // 创建内部缓冲与 DIB section。frame_w/frame_h 必须与桌面分辨率一致。
    bool Init(UINT frame_w, UINT frame_h);

    // 将源 BGRA 帧复制到内部缓冲,然后在上面绘制当前系统光标。
    //   monitor_origin_x/y: 该 DXGI 输出在虚拟桌面中的左上角坐标(主显示器恒为 0,0)。
    //   光标隐藏或位于本输出范围外时,只做复制不绘制。
    void Composite(const BYTE* src_bgra, UINT src_stride, UINT width, UINT height,
                   int monitor_origin_x, int monitor_origin_y);

    BYTE* Data()             { return reinterpret_cast<BYTE*>(dib_bits_); }
    UINT  Stride() const     { return stride_; }
    // 暴露内部 mem_dc_, 供外部用 StretchBlt 把已合成光标的全屏帧缩放输出。
    // 调用方不得销毁此 DC, 也不得 SelectObject 改动其位图。
    HDC   DC()               { return mem_dc_; }

private:
    UINT     width_    = 0;
    UINT     height_   = 0;
    UINT     stride_   = 0;

    HDC      mem_dc_    = nullptr;
    HBITMAP  dib_       = nullptr;
    HBITMAP  old_bmp_   = nullptr;
    void*    dib_bits_  = nullptr;
};
