// A tiny test harness: CHECK records failures and keeps going, RUN prints one line per test.
#pragma once
#include <cstdio>
#include <string>

inline int check_failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            check_failures++;                                                             \
        }                                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                                        \
    do {                                                                                      \
        auto check_a = (a);                                                                   \
        auto check_b = (b);                                                                   \
        if (!(check_a == check_b)) {                                                          \
            std::fprintf(stderr, "%s:%d: CHECK_EQ(%s, %s) failed: %s != %s\n", __FILE__,     \
                         __LINE__, #a, #b, check_show(check_a).c_str(),                       \
                         check_show(check_b).c_str());                                        \
            check_failures++;                                                                 \
        }                                                                                     \
    } while (0)

inline std::string check_show(const std::string& v) { return "\"" + v + "\""; }
inline std::string check_show(const char* v) { return check_show(std::string(v)); }
inline std::string check_show(bool v) { return v ? "true" : "false"; }
template <typename T>
std::string check_show(const T& v) {
    if constexpr (std::is_enum_v<T>) {
        return std::to_string(static_cast<long long>(v));
    } else if constexpr (std::is_arithmetic_v<T>) {
        return std::to_string(v);
    } else {
        return "<value>";
    }
}

#define RUN(test)                                                                         \
    do {                                                                                  \
        int check_before = check_failures;                                                \
        test();                                                                           \
        std::printf("%s %s\n", check_failures == check_before ? "ok  " : "FAIL", #test); \
    } while (0)

#define CHECK_DONE() \
    (check_failures ? (std::fprintf(stderr, "%d check(s) failed\n", check_failures), 1) : 0)
