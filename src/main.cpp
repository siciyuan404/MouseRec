// MouseFollow Recorder — UI 版本
// 主入口: Win32 GUI 应用, 入口点 wWinMain。
// App 负责协调 D2D/主窗/HUD/录制工作线程。
//
// 崩溃捕获系统:
//  - wWinMain 第一行即调用 crash::init(), 确保任何后续崩溃都能生成 dump。
//  - 命令行 --upload-crash <dmp>: 作为独立上传进程运行(由崩溃 filter 拉起)。
//  - 命令行 --crash-test <kind>: 触发指定类型崩溃, 验证 dump 生成。
#include "app.h"
#include "crash/crash_handler.h"
#include "crash/crash_uploader.h"
#include <windows.h>
#include <cstring>

// 把版本号定义转成宽字符串
#define _WSTR(x) L##x
#define WSTR(x)  _WSTR(x)

static bool starts_with(const wchar_t* s, const wchar_t* pre) {
    while (*pre) { if (*s++ != *pre++) return false; }
    return true;
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    // ===== 崩溃捕获系统必须在最前面初始化 =====
    crash::init(WSTR(MOUSEREC_VERSION));

    // 子模式: 独立上传进程(由崩溃 filter 拉起, 不启动 UI)
    if (lpCmdLine && starts_with(lpCmdLine, L"--upload-crash")) {
        // 解析 dmp 路径: --upload-crash "<path>"
        const wchar_t* p = lpCmdLine + wcslen(L"--upload-crash");
        while (*p == L' ') ++p;
        wchar_t path[MAX_PATH] = {};
        if (*p == L'"') {
            ++p;
            size_t i = 0;
            while (*p && *p != L'"' && i < MAX_PATH - 1) path[i++] = *p++;
            path[i] = 0;
        } else {
            wcsncpy_s(path, MAX_PATH, p, _TRUNCATE);
        }
        return crash::run_upload(path);
    }

    // 子模式: 触发崩溃(测试 dump 生成)
    if (lpCmdLine && starts_with(lpCmdLine, L"--crash-test")) {
        int kind = 0;
        const wchar_t* p = lpCmdLine + wcslen(L"--crash-test");
        while (*p == L' ') ++p;
        if (*p) kind = _wtoi(p);
        crash::test_crash(kind);
        // test_crash 若未崩(如 kind 非法), 正常退出
        return 0;
    }

    OutputDebugStringW(L"[main] wWinMain 进入\n");
    App app;
    int ret = app.Run(hInstance, nCmdShow);
    OutputDebugStringW(L"[main] wWinMain 退出\n");
    return ret;
}
