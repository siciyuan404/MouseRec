// 崩溃上报实现: WinHTTP multipart POST。
#include <windows.h>
#include "crash_uploader.h"
#include "ring_log.h"

#include <winhttp.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cwchar>

#pragma comment(lib, "winhttp.lib")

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

// 解析 URL: scheme://host[:port]/path
struct UrlParts {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool https = true;
};

static bool parse_url(const std::wstring& url, UrlParts& out) {
    const wchar_t* schemes[] = { L"http://", L"https://" };
    size_t pos = std::wstring::npos;
    for (auto s : schemes) {
        if (url.rfind(s, 0) == 0) {
            out.https = (s == schemes[1]);
            pos = wcslen(s);
            break;
        }
    }
    if (pos == std::wstring::npos) return false;

    size_t slash = url.find(L'/', pos);
    std::wstring hostport = (slash == std::wstring::npos)
        ? url.substr(pos) : url.substr(pos, slash - pos);
    out.path = (slash == std::wstring::npos) ? L"/" : url.substr(slash);

    size_t colon = hostport.find(L':');
    if (colon != std::wstring::npos) {
        out.host = hostport.substr(0, colon);
        out.port = (INTERNET_PORT)_wtoi(hostport.c_str() + colon + 1);
    } else {
        out.host = hostport;
        out.port = out.https ? 443 : 80;
    }
    return !out.host.empty();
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

    UrlParts u;
    if (!parse_url(url, u)) {
        return 2;
    }

    // 读 dmp 文件
    HANDLE hf = CreateFileW(dmp_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return 3;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(hf, &sz) || sz.QuadPart == 0) { CloseHandle(hf); return 4; }
    std::vector<BYTE> data((size_t)sz.QuadPart);
    DWORD readn = 0;
    BOOL ok = ReadFile(hf, data.data(), (DWORD)data.size(), &readn, nullptr);
    CloseHandle(hf);
    if (!ok || readn != data.size()) return 5;

    // 构造 multipart body
    static const char* boundary = "----MouseRecCrashBoundary9f3k2j";
    std::vector<BYTE> body;

    auto add_str = [&](const char* s) {
        body.insert(body.end(), s, s + strlen(s));
    };

    char head[512];
    const char* fname = "crash.dmp";
    snprintf(head, sizeof(head),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"upload_file_minidump\"; filename=\"%s\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n",
        boundary, fname);
    add_str(head);
    body.insert(body.end(), data.begin(), data.end());
    add_str("\r\n");
    char tail[128];
    snprintf(tail, sizeof(tail), "--%s--\r\n", boundary);
    add_str(tail);

    // 发送
    HINTERNET hs = WinHttpOpen(L"MouseRec/1.0 CrashUploader",
                               WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs) return 6;

    HINTERNET hc = WinHttpConnect(hs, u.host.c_str(), u.port, 0);
    if (!hc) { WinHttpCloseHandle(hs); return 7; }

    HINTERNET hr = WinHttpOpenRequest(hc, L"POST", u.path.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      u.https ? WINHTTP_FLAG_SECURE : 0);
    if (!hr) { WinHttpCloseHandle(hc); WinHttpCloseHandle(hs); return 8; }

    wchar_t hdrs[256];
    swprintf_s(hdrs, L"Content-Type: multipart/form-data; boundary=%S\r\n", boundary);
    ok = WinHttpSendRequest(hr, hdrs, (DWORD)-1,
                            body.data(), (DWORD)body.size(),
                            (DWORD)body.size(), 0);
    if (!ok) { WinHttpCloseHandle(hr); WinHttpCloseHandle(hc); WinHttpCloseHandle(hs); return 9; }

    ok = WinHttpReceiveResponse(hr, nullptr);
    if (!ok) { WinHttpCloseHandle(hr); WinHttpCloseHandle(hc); WinHttpCloseHandle(hs); return 10; }

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(hr,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);

    WinHttpCloseHandle(hr);
    WinHttpCloseHandle(hc);
    WinHttpCloseHandle(hs);

    // 2xx 视为成功
    return (status >= 200 && status < 300) ? 0 : (int)(status + 1000);
}

} // namespace crash
