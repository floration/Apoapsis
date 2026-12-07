#include <cstring>

#include "core/core_log.h"
#include "core/core_test.h"

void test_fail(TestContext* t, const char* file, int line, const char* expr) {
    t->failures += 1;
    // Keep only the file name, not the full path.
    const char* name = file;
    for (const char* c = file; *c; ++c)
        if (*c == '\\' || *c == '/') name = c + 1;
    if (t->report_len + 1 >= t->report_cap) return;
    u32 n = str_format(t->report + t->report_len, t->report_cap - t->report_len, "%s: %s (%s:%d)\n",
                       t->current_test, expr, name, line);
    t->report_len += n;
}

void tests_run(const TestCase* cases, u32 count, TestSummary* summary, TestLineFn* line_out) {
    summary->tests_run = 0;
    summary->tests_failed = 0;
    summary->checks = 0;
    summary->report[0] = 0;

    TestContext t = {};
    t.report = summary->report;
    t.report_cap = sizeof(summary->report);

    for (u32 i = 0; i < count; ++i) {
        t.current_test = cases[i].name;
        t.failures = 0;
        u32 checks_before = t.checks;
        cases[i].fn(&t);
        summary->tests_run += 1;
        if (t.failures) summary->tests_failed += 1;
        if (line_out) {
            char line[256];
            str_format(line, sizeof(line), "  %s %-40s %u checks", t.failures ? "FAIL" : "ok  ", cases[i].name,
                       t.checks - checks_before);
            line_out(line);
        }
    }
    summary->checks = t.checks;
}
