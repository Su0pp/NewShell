#pragma once

#include <cstdio>
#include <sstream>
#include <string>

// As much of a test framework as is needed: a check that fails says where and what, and the program ends with 1.
namespace tests {
inline int checks = 0, failures = 0;
inline void note(bool good, const char* file, int line, const std::string& what) {
    ++checks;
    if (good) return;
    if (++failures <= 40) std::printf("FAIL %s:%d: %s\n", file, line, what.c_str());
}
template <typename T>
std::string shown(const T& value) {
    std::ostringstream out;
    if constexpr (requires { out << value; }) out << value;
    else out << "(a value)";
    return out.str();
}
}  // namespace tests

#define CHECK(condition) tests::note(static_cast<bool>(condition), __FILE__, __LINE__, #condition)
#define CHECK_THAT(condition, words) \
    do { \
        if (const bool good_ = static_cast<bool>(condition); good_) tests::note(true, "", 0, {}); \
        else tests::note(false, __FILE__, __LINE__, words); \
    } while (false)
#define CHECK_EQ(is, should) \
    do { \
        const auto is_ = (is); \
        const auto should_ = (should); \
        tests::note(is_ == should_, __FILE__, __LINE__, std::string(#is) + " is \"" + tests::shown(is_) + "\", not \"" + tests::shown(should_) + "\""); \
    } while (false)

inline int finish(const char* name) {
    std::printf("%s: %d checks, %d failed\n", name, tests::checks, tests::failures);
    return tests::failures ? 1 : 0;
}
