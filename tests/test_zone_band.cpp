// The band test and the checks on Lua's numbers (src/zone_band.hpp). They are constexpr and
// checked by static_assert: building this file is running it.

#include "zone_band.hpp"

#include <cstdio>

using namespace ZoneBand;

namespace {
    constexpr SBands B{16, 96};
    constexpr int    W = 1920, H = 1080;
    constexpr double NaN = __builtin_nan("");
    constexpr double Inf = __builtin_inf();

    // The closed set of names, in the order of the enum.
    static_assert(name(EZone::Left) == "left");
    static_assert(name(EZone::Top) == "top");
    static_assert(name(EZone::TL) == "tl");
    static_assert(name(EZone::BR) == "br");
    static_assert(name(EZone::None) == "none");
    static_assert(name(EZone::Count) == "none");

    // The sides: inside the band, then one pixel past it.
    static_assert(classify(0, 500, W, H, B) == EZone::Left);
    static_assert(classify(15, 500, W, H, B) == EZone::Left);
    static_assert(classify(16, 500, W, H, B) == EZone::None);
    static_assert(classify(1919, 500, W, H, B) == EZone::Right);
    static_assert(classify(1904, 500, W, H, B) == EZone::Right);
    static_assert(classify(1903, 500, W, H, B) == EZone::None);
    static_assert(classify(960, 0, W, H, B) == EZone::Top);
    static_assert(classify(960, 15, W, H, B) == EZone::Top);
    static_assert(classify(960, 16, W, H, B) == EZone::None);
    static_assert(classify(960, 540, W, H, B) == EZone::None);

    // The bottom edge alone is no zone.
    static_assert(classify(960, 1079, W, H, B) == EZone::None);
    static_assert(classify(960, 1064, W, H, B) == EZone::None);

    // The corners, from either side of the corner, and the last pixel of the side before it.
    static_assert(classify(0, 0, W, H, B) == EZone::TL);
    static_assert(classify(95, 0, W, H, B) == EZone::TL);
    static_assert(classify(96, 0, W, H, B) == EZone::Top);
    static_assert(classify(0, 95, W, H, B) == EZone::TL);
    static_assert(classify(0, 96, W, H, B) == EZone::Left);
    static_assert(classify(1919, 0, W, H, B) == EZone::TR);
    static_assert(classify(1824, 0, W, H, B) == EZone::TR);
    static_assert(classify(1823, 0, W, H, B) == EZone::Top);
    static_assert(classify(1919, 95, W, H, B) == EZone::TR);
    static_assert(classify(1919, 96, W, H, B) == EZone::Right);
    static_assert(classify(0, 1079, W, H, B) == EZone::BL);
    static_assert(classify(50, 1079, W, H, B) == EZone::BL);
    static_assert(classify(3, 1000, W, H, B) == EZone::BL);
    static_assert(classify(3, 984, W, H, B) == EZone::BL);
    static_assert(classify(3, 983, W, H, B) == EZone::Left);
    static_assert(classify(1919, 1079, W, H, B) == EZone::BR);
    static_assert(classify(1850, 1079, W, H, B) == EZone::BR);
    static_assert(classify(1916, 1000, W, H, B) == EZone::BR);

    // Outside the box, or a box too small to have bands.
    static_assert(classify(-1, 5, W, H, B) == EZone::None);
    static_assert(classify(5, -1, W, H, B) == EZone::None);
    static_assert(classify(1920, 5, W, H, B) == EZone::None);
    static_assert(classify(5, 1080, W, H, B) == EZone::None);
    static_assert(classify(0, 0, 1, H, B) == EZone::None);
    static_assert(classify(0, 0, W, 1, B) == EZone::None);
    static_assert(classify(0, 0, 0, 0, B) == EZone::None);

    // A small monitor (100 x 40): the corner is 20 (half the height), the band 16.
    static_assert(classify(0, 19, 100, 40, B) == EZone::TL);
    static_assert(classify(0, 20, 100, 40, B) == EZone::BL);
    static_assert(classify(50, 0, 100, 40, B) == EZone::Top);
    static_assert(classify(50, 39, 100, 40, B) == EZone::None);
    static_assert(classify(50, 20, 100, 40, B) == EZone::None);

    // The thickest bands Lua may ask for, on a 400 x 300 monitor: corner 150, band 150.
    constexpr SBands THICK{256, 256};
    static_assert(classify(0, 0, 400, 300, THICK) == EZone::TL);
    static_assert(classify(399, 299, 400, 300, THICK) == EZone::BR);
    static_assert(classify(200, 150, 400, 300, THICK) == EZone::None);
    static_assert(classify(200, 10, 400, 300, THICK) == EZone::Top);

    // configure(band, corner).
    static_assert(bands(16, 96) == B);
    static_assert(bands(1, 1) == SBands{1, 1});
    static_assert(bands(1.9, 1.9) == SBands{1, 1});
    static_assert(bands(BAND_MAX, CORNER_MAX) == SBands{BAND_MAX, CORNER_MAX});
    static_assert(!bands(0, 96));
    static_assert(!bands(-4, 96));
    static_assert(!bands(16, 15));
    static_assert(!bands(BAND_MAX + 1, CORNER_MAX));
    static_assert(!bands(16, CORNER_MAX + 1));
    static_assert(!bands(NaN, 96));
    static_assert(!bands(16, NaN));
    static_assert(!bands(Inf, Inf));
    static_assert(!bands(-Inf, 96));

    // Whole pixels, rounded down.
    static_assert(floorInt(2.9) == 2);
    static_assert(floorInt(-0.5) == -1);
    static_assert(floorInt(-3.0) == -3);
    static_assert(floorInt(0.0) == 0);

    // A monitor's name: letters, digits and . _ : - only.
    static_assert(plausibleName("eDP-1"));
    static_assert(plausibleName("HDMI-A-1"));
    static_assert(plausibleName("HEADLESS-2"));
    static_assert(!plausibleName(""));
    static_assert(!plausibleName("a,b"));
    static_assert(!plausibleName("two words"));
    static_assert(!plausibleName("a\nb"));
    static_assert(!plausibleName("0123456789012345678901234567890123456789012345678901234567890123"
                                 "4"));

    // A box of doubles.
    static_assert(boxOf(1920, 0, 1920, 1080) == SBox{1920, 0, 1920, 1080});
    static_assert(boxOf(-1280, 0, 1280.4, 800.9) == SBox{-1280, 0, 1280, 800});
    static_assert(!boxOf(0, 0, 0, 1080));
    static_assert(!boxOf(0, 0, 1920, 0.5));
    static_assert(!boxOf(NaN, 0, 1920, 1080));
    static_assert(!boxOf(0, Inf, 1920, 1080));
    static_assert(!boxOf(0, 0, Inf, 1080));
    static_assert(!boxOf(2.0e6, 0, 1920, 1080));

    // The rectangle to show, local to the second monitor of two side by side.
    constexpr SBox MON{1920, 0, 1920, 1080};
    static_assert(localRect(1925, 5, 100, 100, MON) == SBox{5, 5, 100, 100});
    static_assert(localRect(1920, 0, 1920, 1080, MON) == SBox{0, 0, 1920, 1080});
    // A pixel or two over the monitor's edge (Lua rounds its size): cut to the monitor.
    static_assert(localRect(1919, 0, 1923, 1080, MON) == SBox{0, 0, 1920, 1080});
    // Further over, on the other monitor, empty, or not a number: nothing.
    static_assert(!localRect(1910, 0, 100, 100, MON));
    static_assert(!localRect(0, 0, 100, 100, MON));
    static_assert(!localRect(1925, 5, 0, 100, MON));
    static_assert(!localRect(1925, 5, 100, 5000, MON));
    static_assert(!localRect(NaN, 5, 100, 100, MON));
    static_assert(!localRect(1925, 5, Inf, 100, MON));
}

int main() {
    std::puts("ok: the zone band rules hold (the static_asserts above are the checks)");
    return 0;
}
