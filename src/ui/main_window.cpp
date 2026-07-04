#include "main_window.h"
#include "d2d_factory.h"
#include <windowsx.h>
#include <commdlg.h>
#include <algorithm>

namespace ui {

namespace {
constexpr int kWindowW = 500;
constexpr int kWindowH = 650;

const std::vector<ZoomLevel>& DefaultLevels() {
    static const std::vector<ZoomLevel> levels = {
        { 1.00f, L"全幅" },
        { 0.75f, L"75%"  },
        { 0.60f, L"60%"  },
        { 0.45f, L"45%"  },
        { 0.33f, L"33%"  },
    };
    return levels;
}

const std::vector<AspectPreset>& DefaultAspects() {
    static const std::vector<AspectPreset> aspects = {
        { 16, 9,  L"横屏",   L"16:9"  },
        { 9,  16, L"竖屏",   L"9:16"  },
        { 1,  1,  L"方屏",   L"1:1"   },
        { 4,  5,  L"信息流", L"4:5"   },
        { 4,  3,  L"经典",   L"4:3"   },
    };
    return aspects;
}

struct SizeU { UINT w, h; };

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

SizeU CropSizeForAspectLevel(UINT screen_w, UINT screen_h, int aspect_num, int aspect_den, float scale) {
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

    return { EvenFloorScaled(base_w, scale), EvenFloorScaled(base_h, scale) };
}
}

const std::vector<AspectPreset>& MainWindow::Aspects() {
    return DefaultAspects();
}

const std::vector<ZoomLevel>& MainWindow::Levels() {
    return DefaultLevels();
}

bool MainWindow::CanDrag(float x, float y) const {
    // 标题栏可拖动
    return PointIn(rc_titlebar_, x, y);
}

bool MainWindow::PointIn(const Rect& r, float x, float y) const {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

void MainWindow::SetRecording(bool recording) {
    recording_ = recording;
    if (recording) {
        merging_ = false;
        merge_anim_ = 0;
    }
    Invalidate();
}

void MainWindow::SetMerging(bool merging) {
    merging_ = merging;
    if (merging) {
        recording_ = false;
        merge_anim_ = 0;
    }
    Invalidate();
}

void MainWindow::StepMergeAnimation() {
    if (!merging_) return;
    merge_anim_ = (merge_anim_ + 1) % 120;
    Invalidate();
}

// ===== 布局 =====
void MainWindow::CalcLayout() {
    float pad = 16.0f;
    float cw = (float)Width();

    // 标题栏(40 高)
    rc_titlebar_ = { 0, 0, cw, 40.0f };
    rc_close_    = { cw - 36.0f, 8.0f, 24.0f, 24.0f };

    float y = rc_titlebar_.y + rc_titlebar_.h + pad;

    // 输出设置组
    rc_grp_output_ = { pad, y, cw - pad * 2, 130.0f };
    {
        float gx = rc_grp_output_.x + 14.0f;
        float gy = rc_grp_output_.y + 32.0f;
        float gw = rc_grp_output_.w - 28.0f;

        rc_path_label_ = { gx, gy, 36.0f, 22.0f };
        rc_path_value_ = { gx + 40.0f, gy, gw - 40.0f - 80.0f, 22.0f };
        rc_browse_     = { gx + gw - 76.0f, gy, 76.0f, 22.0f };

        gy += 36.0f;
        rc_dur_label_ = { gx,        gy, 60.0f, 22.0f };
        rc_dur_value_ = { gx + 64,   gy, 60.0f, 22.0f };
        rc_fps_label_ = { gx + 150,  gy, 30.0f, 22.0f };
        rc_fps_value_ = { gx + 184,  gy, 50.0f, 22.0f };

        gy += 32.0f;
        rc_br_label_ = { gx,        gy, 60.0f, 22.0f };
        rc_br_value_ = { gx + 64,   gy, 80.0f, 22.0f };
    }

    y = rc_grp_output_.y + rc_grp_output_.h + pad;

    // 画幅组
    rc_grp_aspect_ = { pad, y, cw - pad * 2, 92.0f };
    {
        float gx = rc_grp_aspect_.x + 14.0f;
        float gy = rc_grp_aspect_.y + 30.0f;
        float gw = rc_grp_aspect_.w - 28.0f;
        float gap = 6.0f;
        float bw = (gw - gap * 4) / 5;
        rc_aspects_.clear();
        for (int i = 0; i < 5; ++i) {
            rc_aspects_.push_back({ gx + i * (bw + gap), gy, bw, 48.0f });
        }
    }

    y = rc_grp_aspect_.y + rc_grp_aspect_.h + pad;

    // 默认档位组
    rc_grp_level_ = { pad, y, cw - pad * 2, 110.0f };
    {
        float gx = rc_grp_level_.x + 14.0f;
        float gy = rc_grp_level_.y + 32.0f;
        float gw = rc_grp_level_.w - 28.0f;

        rc_levels_.clear();
        float gap = 6.0f;
        float bw = (gw - gap * 4) / 5;
        for (int i = 0; i < 5; ++i) {
            rc_levels_.push_back({ gx + i * (bw + gap), gy, bw, 62.0f });
        }
    }

    y = rc_grp_level_.y + rc_grp_level_.h + pad;

    // 快捷键组
    rc_grp_hotkeys_ = { pad, y, cw - pad * 2, 100.0f };

    y = rc_grp_hotkeys_.y + rc_grp_hotkeys_.h + pad;

    // REC 按钮(居中, 大号)
    float rec_w = 200.0f;
    rc_rec_ = { (cw - rec_w) / 2, y, rec_w, 48.0f };
}
void MainWindow::OnLayout(int width, int height) {
    CalcLayout();
}

// ===== 渲染 =====
void MainWindow::OnRender(ID2D1RenderTarget* rt) {
    auto& f = D2DFactory::Get();
    float dpi = DpiScale();

    // 标题栏
    rt->FillRectangle(
        D2D1::RectF(rc_titlebar_.x, rc_titlebar_.y, rc_titlebar_.x + rc_titlebar_.w, rc_titlebar_.y + rc_titlebar_.h),
        BrBgPanel());

    // 标题文字
    {
        D2D1_RECT_F rc = D2D1::RectF(16, 0, rc_titlebar_.w - 36, rc_titlebar_.h);
        rt->DrawTextW(L"MouseFollow Recorder", 21,
                      f.FormatTitle(), &rc, BrText(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
    }

    // 关闭按钮(×)
    {
        D2D1_RECT_F rc = D2D1::RectF(rc_close_.x, rc_close_.y,
                                     rc_close_.x + rc_close_.w, rc_close_.y + rc_close_.h);
        if (press_close_ && hover_close_) {
            rt->FillRectangle(rc, BrDanger());
        } else if (hover_close_) {
            rt->FillRectangle(rc, BrBorder());
        }
        rt->DrawTextW(L"\u00D7", 1, f.FormatTitle(), &rc, BrText(),
                      D2D1_DRAW_TEXT_OPTIONS_NO_SNAP, DWRITE_MEASURING_MODE_NATURAL);
    }

    // ===== 输出设置组 =====
    DrawGroup(rt, rc_grp_output_, L"输出设置");
    {
        // 路径
        D2D1_RECT_F rcl = RC(rc_path_label_);
        rt->DrawTextW(L"路径:", 3, f.FormatBody(), &rcl, BrTextSub(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

        // 路径值(背景框)
        D2D1_RECT_F pv = RC(rc_path_value_);
        rt->FillRectangle(pv, BrBg());
        rt->DrawRectangle(pv, BrBorder(), 1.0f);
        std::wstring p = settings_.output_path;
        rt->DrawTextW(p.c_str(), (UINT32)p.length(), f.FormatSmall(), &pv,
                      BrText(), D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

        // 浏览按钮
        DrawButton(rt, rc_browse_, L"浏览…", hover_browse_, press_browse_,
                   BrBgPanel(), BrText());

        // 时长 / FPS
        D2D1_RECT_F rdl = RC(rc_dur_label_);
        rt->DrawTextW(L"时长:", 3, f.FormatBody(), &rdl, BrTextSub(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        DrawValueBox(rt, rc_dur_value_,
                     settings_.duration_sec > 0
                     ? std::to_wstring(settings_.duration_sec) + L" 秒"
                     : L"无限");
        D2D1_RECT_F rfl = RC(rc_fps_label_);
        rt->DrawTextW(L"FPS:", 4, f.FormatBody(), &rfl, BrTextSub(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        DrawValueBox(rt, rc_fps_value_, std::to_wstring(settings_.fps));

        // 码率
        D2D1_RECT_F rbl = RC(rc_br_label_);
        rt->DrawTextW(L"码率:", 3, f.FormatBody(), &rbl, BrTextSub(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        DrawValueBox(rt, rc_br_value_, std::to_wstring(settings_.bitrate_mbps) + L" Mbps");
    }

    // ===== 画幅组 =====
    DrawGroup(rt, rc_grp_aspect_, L"画幅 / 平台");
    for (int i = 0; i < (int)Aspects().size(); ++i) {
        const auto& a = Aspects()[i];
        bool selected = (settings_.aspect_index == i);
        bool hover    = (hover_aspect_ == i);
        bool pressed  = (press_aspect_ == i);
        DrawAspectButton(rt, rc_aspects_[i], a, selected, hover, pressed);
    }

    // ===== 默认档位组 =====
    DrawGroup(rt, rc_grp_level_, L"默认档位");
    for (int i = 0; i < 5; ++i) {
        const auto& z = Levels()[i];
        SizeU sz = CropSizeForAspectLevel(screen_w_, screen_h_,
                                          settings_.aspect_num, settings_.aspect_den,
                                          z.scale);
        bool selected = (settings_.default_level == i);
        bool hover    = (hover_level_ == i);
        bool pressed  = (press_level_ == i);
        DrawLevelButton(rt, rc_levels_[i], z, sz.w, sz.h, selected, hover, pressed);
    }
    // ===== 快捷键组 =====
    DrawGroup(rt, rc_grp_hotkeys_, L"快捷键");
    {
        auto draw = [&](int line, const wchar_t* text) {
            D2D1_RECT_F rc = D2D1::RectF(
                rc_grp_hotkeys_.x + 18, rc_grp_hotkeys_.y + 28 + line * 20,
                rc_grp_hotkeys_.x + rc_grp_hotkeys_.w - 18, rc_grp_hotkeys_.y + 48 + line * 20);
            rt->DrawTextW(text, (UINT32)wcslen(text), f.FormatBody(), &rc, BrTextSub(),
                          D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        };
        draw(0, L"F9 开始录制    F10 停止保存    ESC 退出");
        draw(1, L"F6 切换全幅/跟随");
        draw(2, L"F7 缩小一档(更广视野)    F8 放大一档(更窄视野)");
    }

    // ===== REC 按钮 =====
    {
        D2D1_RECT_F rc = RC(rc_rec_);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 8.0f, 8.0f);

        ID2D1SolidColorBrush* bg = merging_ ? BrAccentDim() : (recording_ ? BrDanger() : BrDangerDim());
        if (hover_rec_ && !merging_) bg = BrDanger();

        rt->FillRoundedRectangle(rr, bg);

        const wchar_t* text = merging_ ? L"\u5408\u6210\u4E2D..." : (recording_ ? L"\u25A0 停止" : L"\u25CF 开始录制");
        D2D1_RECT_F trc = D2D1::RectF(rc.left + 18, rc.top, rc.right, rc.bottom - (merging_ ? 8.0f : 0.0f));
        rt->DrawTextW(text, (UINT32)wcslen(text), f.FormatTitle(), &trc, BrText(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

        if (merging_) {
            D2D1_RECT_F track = D2D1::RectF(rc.left + 16.0f, rc.bottom - 11.0f,
                                           rc.right - 16.0f, rc.bottom - 6.0f);
            rt->FillRectangle(track, BrBg());
            float usable = track.right - track.left;
            float chunk_w = usable * 0.38f;
            float t = (float)merge_anim_ / 119.0f;
            float x0 = track.left + (usable - chunk_w) * t;
            D2D1_RECT_F chunk = D2D1::RectF(x0, track.top, x0 + chunk_w, track.bottom);
            rt->FillRectangle(chunk, BrAccent());
        }
    }
}

D2D1_RECT_F MainWindow::RC(const Rect& r) {
    return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
}

void MainWindow::DrawValueBox(ID2D1RenderTarget* rt, const Rect& r, const std::wstring& text) {
    auto& f = D2DFactory::Get();
    D2D1_RECT_F rc = RC(r);
    rt->FillRectangle(rc, BrBg());
    rt->DrawRectangle(rc, BrBorder(), 1.0f);
    rt->DrawTextW(text.c_str(), (UINT32)text.length(), f.FormatSmall(), &rc,
                  BrText(), D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
}

void MainWindow::DrawGroup(ID2D1RenderTarget* rt, const Rect& r, const wchar_t* title) {
    auto& f = D2DFactory::Get();
    D2D1_RECT_F rc = RC(r);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);
    rt->FillRoundedRectangle(rr, BrBgPanel());
    rt->DrawRoundedRectangle(rr, BrBorder(), 1.0f);
    // 标题(覆盖顶部边框)
    D2D1_RECT_F trc = D2D1::RectF(r.x + 12, r.y - 8, r.x + 12 + 200, r.y + 8);
    // 用背景色擦除标题后面的边框线
    rt->FillRectangle(trc, BrBg());
    rt->DrawTextW(title, (UINT32)wcslen(title), f.FormatSmall(), &trc, BrTextSub(),
                  D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
}

void MainWindow::DrawButton(ID2D1RenderTarget* rt, const Rect& r, const wchar_t* text,
                             bool hover, bool pressed,
                             ID2D1SolidColorBrush* bg, ID2D1SolidColorBrush* fg) {
    auto& f = D2DFactory::Get();
    D2D1_RECT_F rc = RC(r);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 4.0f, 4.0f);
    rt->FillRoundedRectangle(rr, hover ? BrBorder() : bg);
    rt->DrawRoundedRectangle(rr, BrBorder(), 1.0f);
    rt->DrawTextW(text, (UINT32)wcslen(text), f.FormatSmall(), &rc, fg,
                  D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
}

void MainWindow::DrawAspectButton(ID2D1RenderTarget* rt, const Rect& r, const AspectPreset& a,
                                   bool selected, bool hover, bool pressed) {
    auto& f = D2DFactory::Get();
    D2D1_RECT_F rc = RC(r);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);

    if (selected) {
        rt->FillRoundedRectangle(rr, BrAccentDim());
    } else {
        rt->FillRoundedRectangle(rr, hover ? BrBgPanel() : BrBg());
    }
    rt->DrawRoundedRectangle(rr, selected ? BrAccent() : BrBorder(),
                             selected ? 2.0f : 1.0f);

    D2D1_RECT_F lrc = D2D1::RectF(r.x + 4, r.y + 5, r.x + r.w - 4, r.y + 24);
    rt->DrawTextW(a.label.c_str(), (UINT32)a.label.length(), f.FormatBody(), &lrc,
                  BrText(), D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

    D2D1_RECT_F hrc = D2D1::RectF(r.x + 4, r.y + 25, r.x + r.w - 4, r.y + 45);
    rt->DrawTextW(a.hint.c_str(), (UINT32)a.hint.length(), f.FormatSmall(), &hrc,
                  BrTextSub(), D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
}
void MainWindow::DrawLevelButton(ID2D1RenderTarget* rt, const Rect& r, const ZoomLevel& z,
                                  UINT w, UINT h,
                                  bool selected, bool hover, bool pressed) {
    auto& f = D2DFactory::Get();
    D2D1_RECT_F rc = RC(r);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);

    if (selected) {
        rt->FillRoundedRectangle(rr, BrAccentDim());
    } else {
        rt->FillRoundedRectangle(rr, hover ? BrBgPanel() : BrBg());
    }
    rt->DrawRoundedRectangle(rr, selected ? BrAccent() : BrBorder(),
                             selected ? 2.0f : 1.0f);

    // 标签(顶行)
    D2D1_RECT_F lrc = D2D1::RectF(r.x + 4, r.y + 6, r.x + r.w - 4, r.y + 24);
    rt->DrawTextW(z.label.c_str(), (UINT32)z.label.length(), f.FormatBody(), &lrc,
                  BrText(), D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

    // 尺寸(底行, 小字)
    wchar_t sz[32];
    swprintf_s(sz, L"%ux%u", w, h);
    D2D1_RECT_F src = D2D1::RectF(r.x + 4, r.y + 34, r.x + r.w - 4, r.y + 56);
    rt->DrawTextW(sz, (UINT32)wcslen(sz), f.FormatSmall(), &src, BrTextSub(),
                  D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
}

int MainWindow::HitAspect(float x, float y) const {
    for (int i = 0; i < (int)rc_aspects_.size(); ++i) {
        if (PointIn(rc_aspects_[i], x, y)) return i;
    }
    return -1;
}
int MainWindow::HitLevel(float x, float y) const {
    for (int i = 0; i < (int)rc_levels_.size(); ++i) {
        if (PointIn(rc_levels_[i], x, y)) return i;
    }
    return -1;
}

// ===== 鼠标 =====
void MainWindow::OnLeftDown(float x, float y) {
    if (PointIn(rc_close_, x, y))    { press_close_ = true; Invalidate(); return; }
    if (recording_ || merging_) return;  // 录制中除关闭外禁用配置
    if (PointIn(rc_browse_, x, y))   { press_browse_ = true; Invalidate(); return; }
    int asp = HitAspect(x, y);
    if (asp >= 0) { press_aspect_ = asp; Invalidate(); return; }
    int lvl = HitLevel(x, y);
    if (lvl >= 0) { press_level_ = lvl; Invalidate(); return; }
    if (PointIn(rc_rec_, x, y))      { press_rec_ = true; Invalidate(); return; }
}

void MainWindow::OnLeftMove(float x, float y) {
    bool changed = false;

    bool h_close  = PointIn(rc_close_, x, y);
    bool busy = recording_ || merging_;
    bool h_browse = !busy && PointIn(rc_browse_, x, y);
    int  h_aspect = busy ? -1 : HitAspect(x, y);
    int  h_level  = busy ? -1 : HitLevel(x, y);
    bool h_rec    = PointIn(rc_rec_, x, y);

    if (h_close != hover_close_)    { hover_close_ = h_close;     changed = true; }
    if (h_browse != hover_browse_)  { hover_browse_ = h_browse;   changed = true; }
    if (h_aspect != hover_aspect_)  { hover_aspect_ = h_aspect;   changed = true; }
    if (h_level != hover_level_)    { hover_level_ = h_level;     changed = true; }
    if (h_rec != hover_rec_)        { hover_rec_ = h_rec;         changed = true; }
    if (changed) Invalidate();
}

void MainWindow::OnLeftUp(float x, float y) {
    // 关闭
    if (press_close_ && PointIn(rc_close_, x, y)) {
        if (on_close_) on_close_();
    }
    // 浏览
    if (!(recording_ || merging_) && press_browse_ && PointIn(rc_browse_, x, y)) {
        wchar_t buf[MAX_PATH] = {};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = Hwnd();
        ofn.lpstrFilter = L"MP4 视频\0*.mp4\0所有文件\0*.*\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        ofn.lpstrDefExt = L"mp4";
        if (GetSaveFileNameW(&ofn)) {
            settings_.output_path = buf;
            user_browsed_path_ = true;
            Invalidate();
        }
    }
    // 画幅选择
    if (!(recording_ || merging_) && press_aspect_ >= 0 && hover_aspect_ == press_aspect_) {
        const auto& a = Aspects()[press_aspect_];
        settings_.aspect_index = press_aspect_;
        settings_.aspect_num = a.num;
        settings_.aspect_den = a.den;
        Invalidate();
    }
    // 档位选择
    if (!(recording_ || merging_) && press_level_ >= 0 && hover_level_ == press_level_) {
        settings_.default_level = press_level_;
        Invalidate();
    }
    // REC
    if (!merging_ && press_rec_ && PointIn(rc_rec_, x, y)) {
        // 文件名时间戳生成统一由 App::OnStartClicked 处理(F9 热键和点击 REC 都走同一逻辑)
        if (on_start_) on_start_(settings_);
    }

    press_close_ = false;
    press_browse_ = false;
    press_aspect_ = -1;
    press_level_ = -1;
    press_rec_ = false;
    Invalidate();
}

void MainWindow::OnMouseLeave() {
    hover_close_ = hover_browse_ = hover_rec_ = false;
    hover_aspect_ = -1;
    hover_level_ = -1;
    Invalidate();
}

bool MainWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    return false;
}

LRESULT MainWindow::NcHitTest(float x, float y) {
    // 标题栏区域可拖动, 但排除关闭按钮
    if (PointIn(rc_titlebar_, x, y) && !PointIn(rc_close_, x, y)) {
        return HTCAPTION;
    }
    return HTCLIENT;
}

} // namespace ui
