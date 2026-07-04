#include "cursor.h"
#include <cstdio>
#include <cstring>

CursorCompositor::~CursorCompositor() {
    if (mem_dc_) {
        if (old_bmp_) SelectObject(mem_dc_, old_bmp_);
        DeleteDC(mem_dc_);
    }
    if (dib_) DeleteObject(dib_);
}

bool CursorCompositor::Init(UINT frame_w, UINT frame_h) {
    width_  = frame_w;
    height_ = frame_h;
    stride_ = frame_w * 4;

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return false;
    mem_dc_ = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc_) {
        fprintf(stderr, "[cursor] CreateCompatibleDC failed\n");
        return false;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = (LONG)frame_w;
    bi.bmiHeader.biHeight      = -(LONG)frame_h;   // 负高 = top-down,与 DXGI 帧一致
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dib_ = CreateDIBSection(mem_dc_, &bi, DIB_RGB_COLORS, &dib_bits_, nullptr, 0);
    if (!dib_) {
        fprintf(stderr, "[cursor] CreateDIBSection failed: %lu\n", GetLastError());
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
        return false;
    }
    old_bmp_ = (HBITMAP)SelectObject(mem_dc_, dib_);
    printf("[cursor] compositor %ux%u stride=%u\n", frame_w, frame_h, stride_);
    return true;
}

void CursorCompositor::Composite(const BYTE* src_bgra, UINT src_stride,
                                 UINT width, UINT height,
                                 int monitor_origin_x, int monitor_origin_y) {
    if (!dib_bits_) return;

    // 1. 拷贝源帧到 DIB buffer(连续 stride=width*4)
    if (src_stride == stride_) {
        memcpy(dib_bits_, src_bgra, (size_t)stride_ * height);
    } else {
        for (UINT y = 0; y < height; ++y) {
            memcpy((BYTE*)dib_bits_ + y * stride_,
                   src_bgra + y * src_stride, stride_);
        }
    }

    // 2. 取系统光标信息
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    ci.flags  = CURSOR_SHOWING;
    if (!GetCursorInfo(&ci)) return;
    if (!(ci.flags & CURSOR_SHOWING)) return;   // 用户隐藏了光标

    // 3. 计算光标在本输出中的本地坐标(虚拟桌面 -> 输出本地)
    int x = ci.ptScreenPos.x - monitor_origin_x;
    int y = ci.ptScreenPos.y - monitor_origin_y;

    // 4. 减去热点偏移,使光标图像的热点对齐 (x, y)
    //    DrawIconEx 把图标的左上角放在 (x, y),而 GetCursorInfo 给的是热点位置。
    ICONINFO ii{};
    if (GetIconInfo(ci.hCursor, &ii)) {
        x -= ii.xHotspot;
        y -= ii.yHotspot;
        if (ii.hbmMask)  DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
    }

    // 5. 在 DIB 上绘制光标(DI_NORMAL 自动 alpha 混合 32-bit 光标)
    DrawIconEx(mem_dc_, x, y, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
    // 备注:
    //   - GDI 写 32bpp DIB 时 alpha 通道可能被清零;MF 编码以 RGB32 输入,alpha 被忽略,视觉上不影响。
    //   - ci.hCursor 是系统共享光标句柄,不可 DestroyCursor。
    //   - 多显示器场景需从 DesktopDuplicator 取该输出的 DesktopCoordinates 传给 monitor_origin_*。
}
