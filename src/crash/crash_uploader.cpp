// 崩溃上报: 拉起独立进程上传 dmp, 避免在崩溃进程内做网络 IO。
// 上传目标通过环境变量 MOUSEREC_CRASH_URL 配置(未配置则跳过)。
// 协议: HTTP POST multipart/form-data, 字段名 upload_file_minidump
//       (兼容 Sentry 的 minidump 上传端点)。
#include <windows.h>
#include "crash_uploader.h"
#include "ring_log.h"
#include "util/http_client.h"

#include <string>

namespace crash {

void spawn_uploader(const wchar_t* dmp_path) {
    if (!dmp_path || !*dmp_path) return;

    wchar_t exe[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return;

    // 命令行: "<exe>" --upload-crash "<dmp>"
    std::wstring cmd = L"\"";
    cmd += exe;
    cmd += L"\" --upload-crash \"";
    cmd += dmp_path;
    cmd += L"\"";

    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // 0x00000008 = DETACHEDPROCESS, 0x08000000 = CREATE_NO_WINDOW
    // (用数值常量, 避免某些 SDK 头文件未暴露宏的情况)
    constexpr DWORD kDetached = 0x00000008 | 0x08000000;
    if (CreateProcessW(nullptr, const_cast<LPWSTR>(cmd.c_str()),
                       nullptr, nullptr, FALSE,
                       kDetached,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static std::wstring get_env(const wchar_t* name) {
    wchar_t buf[2048];
    DWORD n = GetEnvironmentVariableW(name, buf, 2048);
    return (n > 0 && n < 2048) ? std::wstring(buf) : std::wstring();
}

int run_upload(const wchar_t* dmp_path) {
    std::wstring url = get_env(L"MOUSEREC_CRASH_URL");
    if (url.empty()) {
        // 未配置上传端点, 静默跳过
        return 0;
    }
    return util::http_post_file(url, L"upload_file_minidump",
                                dmp_path, L"crash.dmp");
}

} // namespace crash
