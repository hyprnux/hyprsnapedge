// The rule that decides whether this plugin may run in the running Hyprland (src/hyprland_identity.hpp).
// The cases that decide are static_asserts: building this file is checking them; main() checks the
// ones that build strings.

#include "hyprland_identity.hpp"

#include <cstdio>

using namespace HyprlandIdentity;

namespace {
    constexpr std::string_view C1 = "11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947";
    constexpr std::string_view C2 = "2222222222222222222222222222222222222222";

    // Releases and what is not one.
    static_assert(releaseLine("v0.57.2") == SReleaseLine{0, 57});
    static_assert(releaseLine("v0.57.0") == SReleaseLine{0, 57});
    static_assert(!releaseLine("v0.56.0-175-g4bb6844"));
    static_assert(!releaseLine("0.57.2"));
    static_assert(!releaseLine("v0.57"));
    static_assert(!releaseLine("unknown"));
    static_assert(!releaseLine(""));

    // The same commit is the same Hyprland, whatever the tags say.
    static_assert(compare("v0.57.2", C1, "v0.58.0", C1) == EVerdict::Match);
    // Another commit of the same release line is the same API: the libraries check still follows.
    static_assert(compare("v0.57.2", C1, "v0.57.3", C2) == EVerdict::Match);
    // Another release line: paused.
    static_assert(compare("v0.57.2", C1, "v0.58.0", C2) == EVerdict::Mismatch);
    static_assert(compare("v0.56.4", C1, "v0.57.2", C1.substr(0, 39)) == EVerdict::Mismatch);
    // Builds between releases: only the commit can tell.
    static_assert(compare("v0.57.0-12-gabc", C1, "v0.57.0-13-gdef", C2) == EVerdict::Mismatch);
    static_assert(compare("v0.57.0-12-gabc", C1, "v0.57.0-12-gabc", C1) == EVerdict::Match);
    // Nothing to compare: not a reason to pause.
    static_assert(compare("v0.57.2", C1, "", "") == EVerdict::Unknown);
    static_assert(compare("", "", "", "") == EVerdict::Unknown);
    static_assert(compare("v0.57.2", "unknown", "", "") == EVerdict::Unknown);
    static_assert(compare("unknown", C1, "", "") == EVerdict::Unknown);

    // Where the libraries' versions start, and each one.
    static_assert(dependencySuffix("abc_aq_0.16_hu_0.14_hg_0.6_hc_0.1_hlg_0.6") == "_aq_0.16_hu_0.14_hg_0.6_hc_0.1_hlg_0.6");
    static_assert(dependencySuffix("no suffix") == "no suffix");
    static_assert(dependencyVersion("_aq_0.16_hu_0.14_hg_0.6_hc_0.1_hlg_0.7", "_hg_") == "0.6");
    static_assert(dependencyVersion("_aq_0.16_hu_0.14_hg_0.6_hc_0.1_hlg_0.7", "_hlg_") == "0.7");
    static_assert(dependencyVersion("_aq_0.16", "_hu_").empty());
}

int main() {
    int  failures = 0;
    auto expect   = [&](const std::string& got, const std::string& want) {
        if (got == want)
            return;
        std::fprintf(stderr, "got '%s', wanted '%s'\n", got.c_str(), want.c_str());
        ++failures;
    };

    expect(describe("v0.57.2", C1), "0.57");
    expect(describe("v0.57.0-12-gabc", C1), "11cbc6c577b8");
    expect(describe("", ""), "unknown");

    expect(dependencyDifferences("_aq_0.15_hu_0.14_hg_0.5_hc_0.1_hlg_0.6", "_aq_0.15_hu_0.14_hg_0.6_hc_0.1_hlg_0.6"), "hyprgraphics 0.5 -> 0.6");
    expect(dependencyDifferences("_aq_0.15_hu_0.14_hg_0.5_hc_0.1_hlg_0.6", "_aq_0.16_hu_0.14_hg_0.5_hc_0.1_hlg_0.7"), "aquamarine 0.15 -> 0.16, hyprlang 0.6 -> 0.7");
    expect(dependencyDifferences("_aq_0.15", "_aq_0.15"), "");

    return failures == 0 ? 0 : 1;
}
