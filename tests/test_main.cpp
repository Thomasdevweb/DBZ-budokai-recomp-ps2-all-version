#include "test.hpp"

#include <cstring>
#include <exception>

namespace test {

std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}

static int g_failures = 0;

void record_failure(const char* file, int line, const std::string& msg) {
    ++g_failures;
    std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, msg.c_str());
}

} // namespace test

// Usage: ps2-tests [substring-filter]
int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0, failed_cases = 0;
    for (auto& c : test::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        int before = test::g_failures;
        try {
            c.fn();
        } catch (const std::exception& e) {
            test::record_failure(c.name, 0, std::string("unexpected exception: ") + e.what());
        }
        ++run;
        bool ok = test::g_failures == before;
        if (!ok) ++failed_cases;
        std::fprintf(stderr, "[%s] %s\n", ok ? " OK " : "FAIL", c.name);
    }
    std::fprintf(stderr, "%d test(s), %d failed\n", run, failed_cases);
    return failed_cases == 0 ? 0 : 1;
}
