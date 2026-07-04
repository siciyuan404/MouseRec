// HTTP 客户端公共实现: 基于 WinHTTP。
#include "http_client.h"

#include <cstdio>
#include <cstring>

namespace util {

bool parse_url(const std::wstring& url, UrlParts& out) {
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

// 内部: 创建 WinHTTP session + connect + request, 设置超时。
// 失败返回 nullptr; 成功返回 request handle (调用方负责关闭 connect/session)。
struct HttpHandleSet {
    HINTERNET session = nullptr;
    HINTERNET connect = nullptr;
    HINTERNET request = nullptr;
    ~HttpHandleSet() {
        if (request) WinHttpCloseHandle(request);
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    }
};

static bool build_request(const std::wstring& url,
                          const wchar_t* method,
                          const wchar_t* user_agent,
                          uint32_t timeout_ms,
                          HttpHandleSet& hs) {
    UrlParts u;
    if (!parse_url(url, u)) return false;

    hs.session = WinHttpOpen(user_agent,
                             WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs.session) return false;

    // 超时: resolve / connect / send / receive (毫秒)
    WinHttpSetTimeouts(hs.session,
                       (int)timeout_ms, (int)timeout_ms,
                       (int)timeout_ms, (int)timeout_ms);

    hs.connect = WinHttpConnect(hs.session, u.host.c_str(), u.port, 0);
    if (!hs.connect) return false;

    hs.request = WinHttpOpenRequest(hs.connect, method, u.path.c_str(), nullptr,
                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                    u.https ? WINHTTP_FLAG_SECURE : 0);
    return hs.request != nullptr;
}

bool http_get_string(const std::wstring& url, std::string& out_body,
                     uint32_t timeout_ms, const wchar_t* user_agent) {
    HttpHandleSet hs;
    if (!build_request(url, L"GET", user_agent, timeout_ms, hs)) return false;

    if (!WinHttpSendRequest(hs.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return false;
    if (!WinHttpReceiveResponse(hs.request, nullptr)) return false;

    // 状态码
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(hs.request,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) return false;

    // 分块读 body
    DWORD avail = 0;
    out_body.clear();
    for (;;) {
        avail = 0;
        if (!WinHttpQueryDataAvailable(hs.request, &avail)) return false;
        if (avail == 0) break;
        std::vector<char> chunk(avail);
        DWORD readn = 0;
        if (!WinHttpReadData(hs.request, chunk.data(), avail, &readn)) return false;
        out_body.append(chunk.data(), readn);
    }
    return true;
}

int http_download_file(const std::wstring& url,
                       const std::wstring& out_path,
                       uint64_t size_limit_bytes,
                       ProgressCb progress,
                       uint32_t timeout_ms,
                       const wchar_t* user_agent) {
    HttpHandleSet hs;
    if (!build_request(url, L"GET", user_agent, timeout_ms, hs)) return 1;

    if (!WinHttpSendRequest(hs.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return 1;
    if (!WinHttpReceiveResponse(hs.request, nullptr)) return 1;

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(hs.request,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) return 4;

    // Content-Length (可选; chunked 编码时为空)
    uint64_t total = 0;
    DWORD sz_len = sizeof(total);
    WinHttpQueryHeaders(hs.request,
                        WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &total, &sz_len,
                        WINHTTP_NO_HEADER_INDEX);

    HANDLE hf = CreateFileW(out_path.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return 2;

    uint64_t downloaded = 0;
    DWORD avail = 0;
    int rc = 0;
    constexpr DWORD kChunkSize = 65536;
    std::vector<BYTE> buf(kChunkSize);

    for (;;) {
        avail = 0;
        if (!WinHttpQueryDataAvailable(hs.request, &avail)) { rc = 1; break; }
        if (avail == 0) break;
        if (avail > kChunkSize) avail = kChunkSize;

        DWORD readn = 0;
        if (!WinHttpReadData(hs.request, buf.data(), avail, &readn)) { rc = 1; break; }
        if (readn == 0) break;

        DWORD writen = 0;
        if (!WriteFile(hf, buf.data(), readn, &writen, nullptr) || writen != readn) {
            rc = 2; break;
        }
        downloaded += readn;

        if (size_limit_bytes && downloaded > size_limit_bytes) { rc = 3; break; }

        if (progress && !progress(downloaded, total)) { rc = 3; break; }
    }
    CloseHandle(hf);
    if (rc != 0) DeleteFileW(out_path.c_str());
    return rc;
}

int http_post_file(const std::wstring& url,
                   const std::wstring& field_name,
                   const std::wstring& file_path,
                   const std::wstring& filename,
                   const wchar_t* user_agent) {
    // 读文件
    HANDLE hf = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return 3;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(hf, &sz) || sz.QuadPart == 0) { CloseHandle(hf); return 4; }
    std::vector<BYTE> data((size_t)sz.QuadPart);
    DWORD readn = 0;
    BOOL ok = ReadFile(hf, data.data(), (DWORD)data.size(), &readn, nullptr);
    CloseHandle(hf);
    if (!ok || readn != data.size()) return 5;

    // multipart body
    static const char* boundary = "----MouseRecBoundary9f3k2j";
    std::vector<BYTE> body;

    auto add_str = [&](const char* s) {
        body.insert(body.end(), s, s + strlen(s));
    };
    auto add_wstr = [&](const std::wstring& ws) {
        // 简单 ASCII 转换: 宽字符 → 窄字节 (表单字段名/文件名只用 ASCII)
        std::string s;
        s.reserve(ws.size());
        for (wchar_t w : ws) {
            s.push_back(static_cast<char>(w & 0xFF));
        }
        body.insert(body.end(), s.begin(), s.end());
    };

    char head[768];
    snprintf(head, sizeof(head),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"",
        boundary);
    add_str(head);
    add_wstr(field_name);
    add_str("\"; filename=\"");
    add_wstr(filename);
    add_str("\"\r\nContent-Type: application/octet-stream\r\n\r\n");
    body.insert(body.end(), data.begin(), data.end());
    add_str("\r\n");
    char tail[128];
    snprintf(tail, sizeof(tail), "--%s--\r\n", boundary);
    add_str(tail);

    // 发送
    HttpHandleSet hs;
    if (!build_request(url, L"POST", user_agent, 30000, hs)) return 6;

    wchar_t hdrs[256];
    swprintf_s(hdrs, L"Content-Type: multipart/form-data; boundary=%S\r\n", boundary);
    if (!WinHttpSendRequest(hs.request, hdrs, (DWORD)-1,
                            body.data(), (DWORD)body.size(),
                            (DWORD)body.size(), 0)) return 7;
    if (!WinHttpReceiveResponse(hs.request, nullptr)) return 8;

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(hs.request,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    return (status >= 200 && status < 300) ? 0 : (int)(status + 1000);
}

} // namespace util
