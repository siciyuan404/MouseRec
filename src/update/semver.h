// 极简 semver 解析与比较。
// 仅支持 vMAJOR.MINOR.PATCH 三段式 (前导 v 可选), 不解析预发布后缀。
// 用于判断 manifest 中的 version 是否新于当前编译版本。
#pragma once
#include <string>

namespace update {

struct Semver {
    int major = 0;
    int minor = 0;
    int patch = 0;
    bool valid = false;
};

// 解析 "v1.2.3" / "1.2.3"。失败 valid=false。
Semver parse(const wchar_t* s);

// 返回 a > b (a 比 b 新)。任一无效返回 false。
bool newer_than(const Semver& a, const Semver& b);

// 便利重载: 直接传字符串。任一解析失败返回 false。
bool newer_than(const wchar_t* latest, const wchar_t* current);

// 格式化为 "vMAJOR.MINOR.PATCH"。
std::wstring format(const Semver& v);

} // namespace update
