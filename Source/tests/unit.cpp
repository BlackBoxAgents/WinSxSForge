// Runner: forge_tests.exe [text] runs the tests whose name contains text; forge_tests.exe 2/4 the second quarter
// of all, to run the parts at the same time (each needs a TEMP of its own). After a part, -name leaves out that test. Exit code 1 on any failure.
#include "test.h"
#include "folder.h"
#include "signature.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

int crashNow(const char* how);                            // test_diag.cpp

int main(int argc, char** argv) {
    if (argc > 2 && !strcmp(argv[1], "--crash")) return crashNow(argv[2]);
    forge::allowUnsigned = true;                          // the updates of the tests are fakes
    forge::HeldFolder::retryFor = std::chrono::milliseconds(100);              // many tests keep something open for good
    int passed = 0, failed = 0;
    int part = 0, parts = 0, n = 0;
    if (argc > 1 && sscanf_s(argv[1], "%d/%d", &part, &parts) == 2 && (part < 1 || part > parts)) return printf("No such part\n"), 1;
    for (auto& t : tests()) {
        if (parts ? n++ % parts != part - 1 : argc > 1 && !strstr(t.name, argv[1])) continue;
        if (parts && std::any_of(argv + 2, argv + argc, [&](const char* a) { return *a == '-' && !strcmp(a + 1, t.name); })) { printf("%s: left out\n", t.name); continue; }
        int before = failures();
        printf("%s\n", t.name);
        try { t.fn(); } catch (const std::exception& e) { ++failures(); printf("  FAIL exception: %s\n", e.what()); }
        catch (...) { ++failures(); printf("  FAIL unknown exception\n"); }
        (failures() == before ? passed : failed)++;
    }
    printf("%d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
