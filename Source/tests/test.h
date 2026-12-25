// Minimal test framework: TEST registers, CHECK records a failure and goes on.
#pragma once
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include "util.h"

struct TestCase { const char* name; std::function<void()> fn; };
inline std::vector<TestCase>& tests() { static std::vector<TestCase> t; return t; }
inline int& failures() { static int n = 0; return n; }
struct TestRegistrar { TestRegistrar(const char* n, std::function<void()> f) { tests().push_back({n, std::move(f)}); } };

#define TEST(name) static void test_##name(); static TestRegistrar reg_##name(#name, test_##name); static void test_##name()
#define CHECK(c) do { if (!(c)) { ++failures(); printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
// Only the named exception type counts: any other type is a failure of the test
#define CHECK_THROWS_AS(e, T) do { bool t_ = false; try { (void)(e); } catch (const T&) { t_ = true; } catch (...) {} CHECK(t_); } while (0)
#define CHECK_THROWS(e) CHECK_THROWS_AS(e, forge::Error)
#define CHECK_NOTHROW(e) do { try { (void)(e); } catch (...) { CHECK(!"threw"); } } while (0)

// An empty folder in %TEMP%, kept after the test so a failure can be looked at
inline std::wstring freshDir(const wchar_t* name) {
    auto p = std::filesystem::temp_directory_path() / (std::wstring(L"forge_t_") + name);
    std::filesystem::remove_all(forge::longPath(p.wstring()));
    std::filesystem::create_directories(p);
    return p.wstring();
}
inline void putFile(const std::wstring& path, std::string_view content) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    forge::writeFile(path, {reinterpret_cast<const uint8_t*>(content.data()), content.size()});
}
