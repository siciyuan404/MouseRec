// 崩溃捕获实现: Minidump + CRT 拦截 + 友好提示 + 拉起上报进程。
#include "crash_handler.h"
#include "ring_log.h"
#include "crash_uploader.h"

#include <dbghelp.h>
#include <new.h>
#include <signal.h>
#include <exception>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#pragma comment(lib, "dbghelp.lib")

namespace crash {

// 自定义异常码(用于 CRT 转发, 便于在 dump 里识别来源)
constexpr DWORD kExcInvalidParam = 0xE0000001;
constexpr DWORD kExcPureCall     = 0xE0000002;
constexpr DWORD kExcNewFail      = 0xE0000003;
constexpr DWORD kExcTerminate    = 0xE0000004;
constexpr DWORD kExcSigAbrt      = 0xE0000005;

static std::wstring g_version = L"unknown";
static wchar_t      g_exe_dir[MAX_PATH]  = {};
static wchar_t      g_exe_name[MAX_PATH] = {};
static bool         g_in_filter = false;  // 防 filter 重入
static DWORD        g_crash_tid = 0;      // 崩溃线程 ID (crash_worker 用)

static std::wstring make_crash_base(const wchar_t* dir);
static LONG WINAPI  my_exception_filter(EXCEPTION_POINTERS* ep);

// crash_worker: 在独立线程里跑所有崩溃处理重活。
// 崩溃线程(尤其栈溢出)剩余栈极少, 无法直接调用 dbghelp / 复杂逻辑;
// 这个工作线程有 1MB 全新栈, 足够完成 dump + 上传 + 弹框。
struct CrashCtx {
    EXCEPTION_POINTERS* ep;
    DWORD               crashing_tid;
};
static DWORD WINAPI crash_worker(LPVOID p) {
    CrashCtx* ctx = (CrashCtx*)p;
    g_crash_tid = ctx->crashing_tid;
    DWORD code = ctx->ep && ctx->ep->ExceptionRecord ? ctx->ep->ExceptionRecord->ExceptionCode : 0;
    std::wstring dmp = generate_dump(ctx->ep, L"UnhandledException");
    spawn_uploader(dmp.c_str());
    show_crash_dialog(dmp.c_str(), code);
    // 强制终止: 跳过 CRT 清理, 避免栈溢出场景下 CRT 退出路径再次溢出/卡死
    TerminateProcess(GetCurrentProcess(), code);
    return 0;
}

// ===== CRT 钩子: 全部转成 RaiseException, 交给 my_exception_filter 生成 dump =====
static void __cdecl invalid_param_handler(const wchar_t*, const wchar_t*,
                                          const wchar_t*, unsigned int, uintptr_t) {
    RaiseException(kExcInvalidParam, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}
static void __cdecl purecall_handler() {
    RaiseException(kExcPureCall, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}
static int  __cdecl new_handler(size_t) {
    RaiseException(kExcNewFail, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    return 0;  // 不会到达
}
static void         terminate_handler() {
    RaiseException(kExcTerminate, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}
static void __cdecl sigabrt_handler(int) {
    RaiseException(kExcSigAbrt, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

void init(const wchar_t* version) {
    if (version && *version) g_version = version;

    // 记录 exe 目录与文件名(崩溃时 exe 目录可能不可写, 会回退到 %TEMP%)
    wchar_t full[MAX_PATH];
    if (GetModuleFileNameW(nullptr, full, MAX_PATH) > 0) {
        wchar_t* p = wcsrchr(full, L'\\');
        if (p) { *p = 0; wcscpy_s(g_exe_dir, full); wcscpy_s(g_exe_name, p + 1); }
        else   { g_exe_dir[0] = 0; wcscpy_s(g_exe_name, full); }
    }

    SetUnhandledExceptionFilter(my_exception_filter);
    _set_invalid_parameter_handler(invalid_param_handler);
    _set_purecall_handler(purecall_handler);
    _set_new_handler(new_handler);
    signal(SIGABRT, sigabrt_handler);
    std::set_terminate(terminate_handler);

    // 预留 256KB 栈给崩溃 filter: 栈溢出(0xC00000FD)发生时, 默认剩余栈不足,
    // filter 入口 + CreateThread 需要充足栈空间。SetThreadStackGuarantee 保证这段栈在溢出后可用。
    // (64KB 实测不够; filter 入口 + CreateThread 调用链需要更多)
    ULONG stack_guarantee = 256 * 1024;
    SetThreadStackGuarantee(&stack_guarantee);

#ifdef _DEBUG
    // Debug 下关闭 CRT 断言对话框, 让错误走 invalid_param_handler
    _CrtSetReportMode(_CRT_ASSERT, 0);
    _CrtSetReportMode(_CRT_ERROR, 0);
#endif

    LOG("crash handler init ok, version=%S exe=%S", g_version.c_str(), g_exe_name);
}

static std::wstring make_crash_base(const wchar_t* dir) {
    time_t now = time(nullptr);
    tm lt{};
    localtime_s(&lt, &now);
    wchar_t ts[32];
    swprintf_s(ts, L"%04d%02d%02d_%02d%02d%02d",
               lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
               lt.tm_hour, lt.tm_min, lt.tm_sec);
    return std::wstring(dir) + L"\\crash_" + ts;
}

std::wstring generate_dump(EXCEPTION_POINTERS* ep, const wchar_t* reason) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    LOG("=== CRASH === code=0x%08X reason=%S", code, reason ? reason : L"");

    // 先落盘环形日志(exe 目录不可写则回退 %TEMP%)
    const wchar_t* dirs[2] = { g_exe_dir[0] ? g_exe_dir : L".", nullptr };
    wchar_t tmp[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmp) > 0) dirs[1] = tmp;

    DWORD crashing_tid = g_crash_tid;  // 在 crash_worker 里已记录
    std::wstring dmp_path, log_path;
    for (int i = 0; i < 2; ++i) {
        if (!dirs[i]) continue;
        std::wstring base = make_crash_base(dirs[i]);
        dmp_path = base + L".dmp";
        log_path = base + L".log";
        g_log.dump(log_path.c_str());  // 日志先写, 即便 dump 失败也有日志
        HANDLE hFile = CreateFileW(dmp_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            LOG("CreateFile 失败 dir=%S err=%lu, 尝试下一个目录", dirs[i], GetLastError());
            continue;
        }
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId          = crashing_tid;
        mei.ExceptionPointers = ep;
        mei.ClientPointers    = FALSE;
        MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithDataSegs
                          | MiniDumpWithThreadInfo
                          | MiniDumpWithProcessThreadData);
        // 直接调用: crash_worker 线程有 1MB 全新栈, 足够 dbghelp 使用
        BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                                    hFile, type, ep ? &mei : nullptr, nullptr, nullptr);
        CloseHandle(hFile);
        if (!ok) {
            LOG("MiniDumpWriteDump 失败 err=%lu", GetLastError());
            continue;
        }
        LOG("dump 已写入 %S", dmp_path.c_str());
        break;
    }

    return dmp_path;
}

// 崩溃友好提示: 复制信息到剪贴板 + 弹框
void show_crash_dialog(const wchar_t* dmp_path, DWORD code) {
    // 组装可读报告
    wchar_t report[1024];
    swprintf_s(report,
        L"MouseRec 遇到问题需要关闭。\r\n\r\n"
        L"版本: %s\r\n"
        L"异常码: 0x%08X\r\n"
        L"崩溃转储: %s\r\n\r\n"
        L"以上信息已复制到剪贴板, 可粘贴发送给开发者。",
        g_version.c_str(), code, dmp_path ? dmp_path : L"(生成失败)");

    // 复制到剪贴板(带重试, 崩溃上下文剪贴板可能被占)
    for (int i = 0; i < 5; ++i) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            size_t bytes = (wcslen(report) + 1) * sizeof(wchar_t);
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (g) {
                memcpy(GlobalLock(g), report, bytes);
                GlobalUnlock(g);
                SetClipboardData(CF_UNICODETEXT, g);
            }
            CloseClipboard();
            break;
        }
        Sleep(50);
    }

    // 静默模式(环境变量 MOUSEREC_CRASH_SILENT=1): 仅写剪贴板, 不弹框, 便于自动化测试/无头场景
    wchar_t val[8] = {};
    if (GetEnvironmentVariableW(L"MOUSEREC_CRASH_SILENT", val, 8) > 0 && val[0] == L'1') {
        return;
    }

    MessageBoxW(nullptr, report, L"MouseRec 崩溃",
                MB_TOPMOST | MB_ICONERROR | MB_OK);
}

static LONG WINAPI my_exception_filter(EXCEPTION_POINTERS* ep) {
    // 防 filter 重入(在 filter 内部再次崩溃)
    if (g_in_filter) {
        // 重入时尽量直接终止, 不再尝试任何复杂操作
        TerminateProcess(GetCurrentProcess(),
                         ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    g_in_filter = true;

    // 极简入口: 只做 CreateThread + WaitForSingleObject + TerminateProcess。
    // 崩溃线程(尤其栈溢出)剩余栈极少, 不能在此调用 dbghelp / std::wstring 等。
    // 所有重活由 crash_worker 在 1MB 全新栈上完成。
    // 栈溢出(0xC00000FD)场景: 依赖 SetThreadStackGuarantee(256KB) 保证 filter 入口可运行;
    // 若 guarantee 仍不足, WER LocalDumps(Step 4) 会兜底生成系统级 dmp。
    CrashCtx ctx{ ep, GetCurrentThreadId() };
    HANDLE th = CreateThread(nullptr, 0, crash_worker, &ctx, 0, nullptr);
    if (th) {
        WaitForSingleObject(th, 30000);  // crash_worker 末尾会 TerminateProcess
        CloseHandle(th);
    }
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER;  // 不会到达
}

// ===== 测试用: 触发各类崩溃 =====
// 纯虚测试用的类必须放在文件作用域(局部类不允许未定义的纯虚函数)
namespace {
struct PureBase {
    virtual void f() = 0;
    PureBase() { call_f(this); }          // 构造期间通过指针做虚调用 → vtable 仍是 Base → purecall
    static void call_f(PureBase* b) { b->f(); }
    virtual ~PureBase() {}
};
struct PureDerived : PureBase { void f() override {} };
}

static void stack_overflow_rec() {
    volatile char buf[8192];
    (void)buf;
    stack_overflow_rec();
}

void test_crash(int kind) {
    switch (kind) {
    case 0: {  // 空指针写 → 访问违规(volatile 防 Release 优化掉死存储)
        volatile int* p = nullptr;
        *p = 1;
        break;
    }
    case 1: {  // 纯虚调用: Base 构造期间 vtable 指向 Base, 调用纯虚 → purecall
        PureDerived d;
        (void)d;
        break;
    }
    case 2: {  // new 失败 → bad_alloc 未捕获 → terminate_handler
        while (true) { new int[INT_MAX]; }
        break;
    }
    case 3: {  // abort → SIGABRT
        abort();
        break;
    }
    case 4: {  // 栈溢出 → EXCEPTION_STACK_OVERFLOW
        stack_overflow_rec();
        break;
    }
    case 5: {  // invalid_parameter → strcpy_s 缓冲不足
        char dst[4];
        strcpy_s(dst, sizeof(dst), "toolong");
        (void)dst;
        break;
    }
    default:
        break;
    }
}

} // namespace crash
