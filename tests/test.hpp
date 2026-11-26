// Minimal in-house test framework (DEC-009). Tests self-register; the
// runner reports every failure and returns non-zero if any test failed.
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace test {

struct Case { const char* name; std::function<void()> fn; };
std::vector<Case>& registry();
void record_failure(const char* file, int line, const std::string& msg);

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

} // namespace test

#define TEST_CAT2(a, b) a##b
#define TEST_CAT(a, b) TEST_CAT2(a, b)
#define TEST_CASE(name)                                                              \
    static void TEST_CAT(test_fn_, __LINE__)();                                      \
    static test::Registrar TEST_CAT(test_reg_, __LINE__)(name, TEST_CAT(test_fn_, __LINE__)); \
    static void TEST_CAT(test_fn_, __LINE__)()

#define CHECK(cond)                                                                  \
    do { if (!(cond)) test::record_failure(__FILE__, __LINE__, "CHECK(" #cond ")"); } while (0)

#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        if (!((a) == (b)))                                                           \
            test::record_failure(__FILE__, __LINE__, "CHECK_EQ(" #a ", " #b ")");   \
    } while (0)

// Passes if expr throws an exception of type ex.
#define CHECK_THROWS(ex, expr)                                                       \
    do {                                                                             \
        bool thrown_ = false;                                                        \
        try { (void)(expr); } catch (const ex&) { thrown_ = true; }                  \
        if (!thrown_) test::record_failure(__FILE__, __LINE__, "expected " #ex ": " #expr); \
    } while (0)
