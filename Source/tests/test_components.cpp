#include "test.h"
#include "catalog.h"
#include "components.h"
using namespace forge;

TEST(component_names) {
    auto c = parseComponent(L"amd64_microsoft-windows-c...appxmain.resources_31bf3856ad364e35_10.0.26100.9818_en-us_2e60fe2780717adc");
    CHECK(c && c->arch == L"amd64" && c->language == L"en-us" && c->version.v[3] == 9818);
    CHECK(!parseComponent(L"Manifests"));
    CHECK(checkpointOfFamily(26100) == 1742 && checkpointOfFamily(28000) == 0);
}
TEST(known_key) {
    CHECK(knownKey(L"AMD64_Foo_31BF3856AD364E35_10.0.26100.1_none_0123456789ABCDEF") == L"amd64_foo_31bf3856ad364e35|none");
    CHECK(knownKey(L"Manifests") == L"");
}
TEST(families) {
    const std::pair<uint32_t, uint32_t> families[] = {{19041, 19041}, {19045, 19041}, {19046, 19046}, {22000, 22000}, {22621, 22621}, {22631, 22621}, {26100, 26100}, {26300, 26100}, {28000, 28000}, {30000, 30000}};
    for (auto& [build, family] : families) CHECK(familyOf(build) == family);
    for (uint32_t f : {19041, 22621, 26100, 28000, 30000}) CHECK(supportedFamily(f));
    for (uint32_t f : {0, 17763, 19040, 20348, 22000, 25398}) CHECK(!supportedFamily(f));
}
TEST(versions) {
    CHECK(versionsOfFamily(26100).size() == 3 && versionsOfFamily(28000).size() == 1 && versionsOfFamily(1).empty());
    CHECK((versionsOfFamily(22621) == std::vector<std::wstring>{L"22H2", L"23H2"} && versionsOfFamily(19041) == std::vector<std::wstring>{L"2004", L"20H2", L"21H1", L"21H2", L"22H2"}));
    for (uint32_t family = 19041; family < 40000; family++) for (auto& v : versionsOfFamily(family)) CHECK(!firstMonthOf(family, v).empty());      // a new version needs its first month too
    CHECK(firstMonthOf(26100, L"99H9").empty() && firstMonthOf(19041, L"22H2") != firstMonthOf(22621, L"22H2"));
    auto a = parseComponent(L"x86_n_1_10.0.26100.2_none_0123456789abcdef"), b = parseComponent(L"x86_n_1_10.0.26100.10_none_0123456789abcdef");
    CHECK(a && b && a->version < b->version);
}
