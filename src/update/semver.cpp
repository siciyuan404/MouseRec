// 极简 semver 实现。
#include "semver.h"
#include <cwchar>
#include <cstdio>

namespace update {

Semver parse(const wchar_t* s) {
    Semver v;
    if (!s) return v;
    if (*s == L'v' || *s == L'V') ++s;
    // 只接受数字.数字.数字, 末尾可有 dirty 后缀 (git describe 可能产出 "0.1.0-dirty")
    // 用 swscanf 解析前 3 段, 后面允许任意字符。
    int n = swscanf_s(s, L"%d.%d.%d", &v.major, &v.minor, &v.patch);
    if (n != 3) return v;
    // 防止类似 "1.2" 也算 valid — 上面 n!=3 已挡住
    v.valid = true;
    return v;
}

bool newer_than(const Semver& a, const Semver& b) {
    if (!a.valid || !b.valid) return false;
    if (a.major != b.major) return a.major > b.major;
    if (a.minor != b.minor) return a.minor > b.minor;
    return a.patch > b.patch;
}

bool newer_than(const wchar_t* latest, const wchar_t* current) {
    return newer_than(parse(latest), parse(current));
}

std::wstring format(const Semver& v) {
    wchar_t buf[32];
    swprintf_s(buf, L"v%d.%d.%d", v.major, v.minor, v.patch);
    return buf;
}

} // namespace update
