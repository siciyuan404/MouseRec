// HTTP 客户端公共封装: 基于 WinHTTP。
// 抽离自 crash_uploader.cpp, 供崩溃上报 + 自动更新复用。
//
// 设计原则:
//  - 同步 API (调用方自己起线程)
//  - 不抛异常, 通过返回码/出参传递结果
//  - 支持 GET (下载到内存/分块流式) 和 POST multipart
#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <functional>

namespace util {

// URL 拆解: scheme://host[:port]/path[?query]
struct UrlParts {
    std::wstring host;
    std::wstring path = L"/";          // 含 query
    INTERNET_PORT port = 0;
    bool https = true;
};

bool parse_url(const std::wstring& url, UrlParts& out);

// 进度回调 (用于流式下载): 已下载字节 / 总字节。返回 false 中止下载。
using ProgressCb = std::function<bool(uint64_t downloaded, uint64_t total)>;

// GET 文本: 把响应体当作 UTF-8 字符串返回。失败返回 false。
// 适合拉取 manifest (小文件)。
bool http_get_string(const std::wstring& url, std::string& out_body,
                     uint32_t timeout_ms = 15000,
                     const wchar_t* user_agent = L"MouseRec/1.0");

// GET 流式下载: 分块写入 out_path 文件。
// progress 可选; size_limit_bytes 为硬上限, 0 表示不限。
// 返回码: 0 成功; 非 0 失败 (1=网络错误, 2=文件错误, 3=超限, 4=HTTP 状态非 2xx)。
int http_download_file(const std::wstring& url,
                       const std::wstring& out_path,
                       uint64_t size_limit_bytes,
                       ProgressCb progress = nullptr,
                       uint32_t timeout_ms = 60000,
                       const wchar_t* user_agent = L"MouseRec/1.0");

// POST multipart/form-data: 上传一个文件字段。
// url: 端点; field_name: 表单字段名; file_path: 待上传文件; filename: 表单中的文件名。
// 兼容 Sentry minidump 端点 (field_name=upload_file_minidump)。
// 返回 0=成功; 非 0=失败。
int http_post_file(const std::wstring& url,
                   const std::wstring& field_name,
                   const std::wstring& file_path,
                   const std::wstring& filename,
                   const wchar_t* user_agent = L"MouseRec/1.0");

} // namespace util
