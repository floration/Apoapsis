#pragma once
// Minimal headless test framework. Tests are plain functions listed explicitly in an
// array (no self-registering global constructors). The runner is used both by
// `apoapsis.exe --test` and by the background test thread on every normal launch.

#include <cmath>

#include "core/core_types.h"

struct TestContext {
    const char* current_test;
    u32 checks;
    u32 failures;  // failures inside the current test
    char* report;  // failure text accumulates here
    u32 report_len;
    u32 report_cap;
};

typedef void TestFn(TestContext* t);

struct TestCase {
    const char* name;
    TestFn* fn;
};

struct TestSummary {
    u32 tests_run;
    u32 tests_failed;
    u32 checks;
    f64 seconds;
    char report[4096];  // one line per failed check, truncated if huge
};

void test_fail(TestContext* t, const char* file, int line, const char* expr);

// Runs every case. `line_out` (optional) receives a human-readable line per test.
typedef void TestLineFn(const char* line);
void tests_run(const TestCase* cases, u32 count, TestSummary* summary, TestLineFn* line_out);

#define TEST_CHECK(t, cond)                                                    \
    do {                                                                       \
        (t)->checks++;                                                         \
        if (!(cond)) test_fail((t), __FILE__, __LINE__, #cond);                \
    } while (0)

#define TEST_NEAR(t, a, b, eps) TEST_CHECK(t, std::fabs((double)(a) - (double)(b)) <= (double)(eps))
