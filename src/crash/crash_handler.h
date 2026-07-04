// 崩溃捕获系统: Minidump + CRT 拦截 + WER 配合 + 友好提示 + 上报拉起。
// init() 必须在 wWinMain 第一行调用(在任何 COM/MF/D2D 初始化之前)。
#pragma once
#include <windows.h>
#include <string>

namespace crash {

// 初始化所有崩溃捕获钩子:
//  - SetUnhandledExceptionFilter
//  - _set_invalid_parameter_handler / _set_purecall_handler / _set_new_handler
//  - signal(SIGABRT) / std::set_terminate
// version: 版本号(写入日志/上报), 例 L"0.1.0"
void init(const wchar_t* version);

// 生成 minidump + 环形日志(ep 可为 nullptr)。返回 dump 文件路径。
// reason: 崩溃原因字符串, 写入日志头部。
std::wstring generate_dump(EXCEPTION_POINTERS* ep, const wchar_t* reason);

// 友好崩溃对话框 + 剪贴板复制(Step 12)。
void show_crash_dialog(const wchar_t* dmp_path, DWORD code);

// 触发指定类型崩溃, 仅供测试。
// kind: 0=空指针写, 1=纯虚调用, 2=new 失败, 3=abort, 4=栈溢出, 5=invalid_parameter
void test_crash(int kind);
}
