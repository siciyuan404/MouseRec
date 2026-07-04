// RingLog 实现。定长数组, 零堆分配, 崩溃路径可安全调用。
#include "ring_log.h"
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <ctime>

namespace crash {
RingLog g_log;
}

void crash::RingLog::log(const char* fmt, ...) {
    char buf[kEntrySize];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, kEntrySize, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n >= kEntrySize) n = kEntrySize - 1;  // 截断, 留位置给 '\0'
    buf[n] = '\0';

    // 加一个简短时间戳前缀(秒级), 便于回看时序; 不占额外条目。
    char    final_buf[kEntrySize];
    time_t  now = time(nullptr);
    tm      lt{};
    localtime_s(&lt, &now);
    int pre = snprintf(final_buf, kEntrySize, "[%02d:%02d:%02d] ",
                       lt.tm_hour, lt.tm_min, lt.tm_sec);
    if (pre < 0) pre = 0;
    if (pre >= kEntrySize) pre = kEntrySize - 1;
    int remain = kEntrySize - 1 - pre;
    strncpy_s(final_buf + pre, remain + 1, buf, remain);
    final_buf[kEntrySize - 1] = '\0';

    std::lock_guard<std::mutex> lk(mu_);
    Entry& e = entries_[head_];
    e.seq = ++seq_;
    memcpy(e.text, final_buf, kEntrySize);
    head_ = (head_ + 1) % kCount;
}

bool crash::RingLog::dump(const wchar_t* path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return false;

    std::lock_guard<std::mutex> lk(mu_);
    fprintf(f, "=== MouseRec RingLog dump ===\n");
    int total = (seq_ < kCount) ? seq_ : kCount;
    fprintf(f, "entries: %d (seq=%d)\n\n", total, seq_);

    // 写满后 head_ 指向最旧; 未写满时最旧在索引 0。
    int start = (seq_ < kCount) ? 0 : head_;
    int idx   = start;
    for (int i = 0; i < total; ++i) {
        Entry& e = entries_[idx];
        if (e.seq > 0) {
            fprintf(f, "%s\n", e.text);
        }
        idx = (idx + 1) % kCount;
    }
    fprintf(f, "\n=== end ===\n");
    fclose(f);
    return true;
}
