#pragma once
// 主控制窗: 配置 + REC 按钮。
// 自绘无边框 + 自定义标题栏(标题 + 关闭按钮) + GROUPBOX 分组布局。
#include "base_window.h"
#include <d2d1.h>
#include <string>
#include <vector>
#include <functional>
#include <ctime>

namespace ui {

// 录制配置(由 App 传入/读出)
struct RecSettings {
    std::wstring output_path = L"output.mp4";
    int  duration_sec   = 0;   // 0 = 无限制
    int  fps            = 30;
    int  bitrate_mbps   = 16;
    int  default_level  = 2;   // 默认档位 0..4
    int  aspect_index   = 0;   // 画幅预设
    int  aspect_num     = 16;  // 宽高比: 宽
    int  aspect_den     = 9;   // 宽高比: 高
};

struct AspectPreset {
    int num;
    int den;
    std::wstring label;
    std::wstring hint;
};

// 5 档 Zoom 配置(与 main.cpp 一致)
struct ZoomLevel {
    float scale;
    std::wstring label;
};

class MainWindow : public BaseWindow {
public:
    using OnStartCb = std::function<void(const RecSettings&)>;
    using OnCloseCb = std::function<void()>;

    // 设置回调
    void SetOnStart(OnStartCb cb)  { on_start_ = std::move(cb); }
    void SetOnClose(OnCloseCb cb)  { on_close_ = std::move(cb); }

    // 读取/写入当前配置
    const RecSettings& Settings() const { return settings_; }
    void SetSettings(const RecSettings& s) { settings_ = s; Invalidate(); }

    // 录制状态切换: 录制中禁用配置区, REC 按钮变 STOP
    void SetRecording(bool recording);
    void SetMerging(bool merging);
    void StepMergeAnimation();

    // 屏幕分辨率(用于显示档位实际尺寸)
    void SetScreenSize(UINT w, UINT h) { screen_w_ = w; screen_h_ = h; Invalidate(); }

protected:
    void OnRender(ID2D1RenderTarget* rt) override;
    void OnLayout(int width, int height) override;
    void OnLeftDown(float x, float y) override;
    void OnLeftMove(float x, float y) override;
    void OnLeftUp(float x, float y) override;
    void OnMouseLeave() override;
    bool OnMessage(UINT msg, WPARAM wp, LPARAM lp) override;
    bool CanDrag(float x, float y) const override;
    LRESULT NcHitTest(float x, float y) override;

private:
    // ===== 控件几何 =====
    struct Rect { float x, y, w, h; };

    // 标题栏
    Rect rc_titlebar_{};
    Rect rc_close_{};       // 关闭按钮
    bool hover_close_ = false;
    bool press_close_ = false;

    // 输出设置组
    Rect rc_grp_output_{};
    Rect rc_path_label_{};
    Rect rc_path_value_{};
    Rect rc_browse_{};       // 浏览... 按钮
    bool hover_browse_ = false;
    bool press_browse_ = false;

    Rect rc_dur_label_{};
    Rect rc_dur_value_{};
    Rect rc_fps_label_{};
    Rect rc_fps_value_{};
    Rect rc_br_label_{};
    Rect rc_br_value_{};

    // 画幅组
    Rect rc_grp_aspect_{};
    std::vector<Rect> rc_aspects_{};
    int  hover_aspect_ = -1;
    int  press_aspect_ = -1;

    // 默认档位组
    Rect rc_grp_level_{};
    std::vector<Rect> rc_levels_{};  // 5 个档位按钮
    int  hover_level_ = -1;
    int  press_level_ = -1;

    // 快捷键组
    Rect rc_grp_hotkeys_{};

    // REC 按钮
    Rect rc_rec_{};
    bool hover_rec_ = false;
    bool press_rec_ = false;

    // ===== 状态 =====
    RecSettings settings_;
    bool   recording_ = false;
    bool   merging_ = false;
    int    merge_anim_ = 0;
    bool   user_browsed_path_ = false;  // 用户是否通过"浏览"选了路径(否则每次录制自动生成时间戳)
    UINT   screen_w_ = 1920, screen_h_ = 1080;

    OnStartCb on_start_;
    OnCloseCb on_close_;

    // ===== 辅助 =====
    void CalcLayout();
    bool PointIn(const Rect& r, float x, float y) const;
    static D2D1_RECT_F RC(const Rect& r);
    void DrawGroup(ID2D1RenderTarget* rt, const Rect& r, const wchar_t* title);
    void DrawButton(ID2D1RenderTarget* rt, const Rect& r, const wchar_t* text,
                    bool hover, bool pressed,
                    ID2D1SolidColorBrush* bg, ID2D1SolidColorBrush* fg);
    void DrawAspectButton(ID2D1RenderTarget* rt, const Rect& r, const AspectPreset& a,
                          bool selected, bool hover, bool pressed);
    void DrawLevelButton(ID2D1RenderTarget* rt, const Rect& r, const ZoomLevel& z,
                         UINT w, UINT h, bool selected, bool hover, bool pressed);
    void DrawValueBox(ID2D1RenderTarget* rt, const Rect& r, const std::wstring& text);

    // 画幅 + 5 档
    static const std::vector<AspectPreset>& Aspects();
    static const std::vector<ZoomLevel>& Levels();
    int  HitAspect(float x, float y) const;
    int  HitLevel(float x, float y) const;
};

} // namespace ui
