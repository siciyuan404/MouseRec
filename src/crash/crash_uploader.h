// 崩溃上报: 拉起独立进程上传 dmp, 避免在崩溃进程内做网络 IO。
// 上传目标通过环境变量 MOUSEREC_CRASH_URL 配置(未配置则跳过)。
// 协议: HTTP POST multipart/form-data, 字段名 upload_file_minidump
//       (兼容 Sentry 的 minidump 上传端点)。
#pragma once
#include <windows.h>

namespace crash {

// 在崩溃 filter 内调用: 用 "<exepath> --upload-crash <dmp>" 拉起独立进程。
// 父进程(崩溃中)立即返回, 上传在子进程里异步完成。
void spawn_uploader(const wchar_t* dmp_path);

// 独立上传进程入口: 读取 dmp + 环境变量 URL, POST 上传。
// 返回 0=成功或未配置, 非 0=出错。
int run_upload(const wchar_t* dmp_path);
}
