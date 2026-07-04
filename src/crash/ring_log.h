// RingLog: 固定容量环形日志缓冲, 用于崩溃前"留遗言"。
// - 全局单例 g_log, 线程安全。
// - 256 条 × 256 字节, 崩溃时由 crash_handler 落盘。
// - 内部使用定长数组, 不分配堆内存, 可在崩溃 filter 中安全调用。
#pragma once
#include <mutex>

namespace crash {

class RingLog {
public:
    static constexpr int kCount    = 256;  // 条目数
    static constexpr int kEntrySize = 256; // 单条最大字节数(含 '\0')

    // 写入一条日志(printf 风格), 线程安全。
    void log(const char* fmt, ...);

    // 把缓冲区内容按时间顺序写入 path(覆盖写)。崩溃路径调用。
    bool dump(const wchar_t* path);

private:
    struct Entry {
        int  seq = 0;                  // 单调递增序号; 0 表示空槽
        char text[kEntrySize]{};
    };
    Entry           entries_[kCount]{};
    int             head_ = 0;         // 下一个写入位置(写满后即最旧条目位置)
    int             seq_  = 0;         // 已写入总条数(>kCount 表示已绕回)
    std::mutex      mu_;
};

// 全局实例(构造不依赖其他全局, 无静态初始化顺序问题)。
extern RingLog g_log;
}

// 用法: LOG("抓帧 dt=%d", dt);
#define LOG(...) ::crash::g_log.log(__VA_ARGS__)
