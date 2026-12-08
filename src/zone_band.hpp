#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// The pure part of hyprsnapedge: which zone name a pointer position gives, and the checks on the
// numbers Lua hands the plugin. Integers in, a name out; no Hyprland include and no allocation, so
// tests/test_zone_band.cpp checks it with the compiler alone (static_asserts: building it is
// running it) and the motion path of plugin.cpp calls it on every pointer move.
//
// The names are the closed set a Lua handler maps to a zone: left, right, the four corners
// (tl, tr, bl, br), "top" for the maximized window and "none" for no zone.
namespace ZoneBand {

    // Same order as NAMES.
    enum class EZone : uint8_t { Left, Right, Top, TL, TR, BL, BR, None, Count };

    inline constexpr std::array<std::string_view, 8> NAMES = {"left", "right", "top", "tl", "tr", "bl", "br", "none"};
    static_assert(NAMES.size() == static_cast<size_t>(EZone::Count));

    [[nodiscard]] constexpr std::string_view name(EZone zone) noexcept {
        const auto index = static_cast<size_t>(zone);
        return index < NAMES.size() ? NAMES[index] : NAMES[static_cast<size_t>(EZone::None)];
    }

    // Numbers further out than this are not coordinates of any screen. Every comparison below is
    // written so that NaN and infinity fail it.
    inline constexpr double LIMIT = 1.0e6;

    [[nodiscard]] constexpr bool sane(double v) noexcept {
        return v > -LIMIT && v < LIMIT;
    }

    // The integer below or at v. Only for a number `sane` accepted: the conversion is then defined.
    [[nodiscard]] constexpr int floorInt(double v) noexcept {
        const int truncated = static_cast<int>(v);
        return static_cast<double>(truncated) > v ? truncated - 1 : truncated;
    }

    // The thickness of the edge band and the size of the corner zones, in layout pixels.
    struct SBands {
        int  band   = 16;
        int  corner = 96;

        bool operator==(const SBands&) const = default;
    };

    inline constexpr SBands DEFAULT_BANDS{16, 96};
    inline constexpr int    BAND_MAX   = 256;
    inline constexpr int    CORNER_MAX = 2048;

    // What Lua's configure(band, corner) may ask for: 1 <= band <= BAND_MAX, band <= corner <=
    // CORNER_MAX. Anything else (a NaN, a negative number, a corner thinner than its band) is nullopt
    // and the bands stay as they were.
    [[nodiscard]] constexpr std::optional<SBands> bands(double band, double corner) noexcept {
        if (!(band >= 1.0 && band <= BAND_MAX && corner >= band && corner <= CORNER_MAX))
            return std::nullopt;
        return SBands{floorInt(band), floorInt(corner)};
    }

    // The zone at (rx, ry), the pointer relative to the top left of a monitor of w x h pixels (its
    // whole box: a bar or a dock the user reserved does not move the bands, only the rectangles
    // Lua draws). A position outside the box, or a box under 2 pixels, is none.
    //
    //   along a side, within `band` of it       the side's zone: left, right, top (maximized)
    //   ... and within `corner` of a corner     that corner: tl, tr, bl, br
    //   the bottom edge alone                   none: the bottom edge is left free for a dock
    //
    // On a small monitor the corner never exceeds half a side and the band never exceeds the
    // corner, so no two bands overlap.
    [[nodiscard]] constexpr EZone classify(int rx, int ry, int w, int h, const SBands& configured) noexcept {
        if (w < 2 || h < 2 || rx < 0 || ry < 0 || rx >= w || ry >= h)
            return EZone::None;
        const int  corner = std::min({configured.corner, w / 2, h / 2});
        const int  band   = std::min(configured.band, corner);
        const bool left = rx < band, right = rx >= w - band, top = ry < band, bottom = ry >= h - band;
        if (!left && !right && !top && !bottom)
            return EZone::None;
        const bool nearLeft = rx < corner, nearRight = rx >= w - corner, nearTop = ry < corner, nearBottom = ry >= h - corner;
        if ((top && nearLeft) || (left && nearTop))
            return EZone::TL;
        if ((top && nearRight) || (right && nearTop))
            return EZone::TR;
        if ((bottom && nearLeft) || (left && nearBottom))
            return EZone::BL;
        if ((bottom && nearRight) || (right && nearBottom))
            return EZone::BR;
        if (top)
            return EZone::Top;
        if (left)
            return EZone::Left;
        if (right)
            return EZone::Right;
        return EZone::None;
    }

    // Whether `n` can be the name of a monitor: 1 to 64 of letters, digits and . _ : - (eDP-1,
    // HDMI-A-1, HEADLESS-2). A comma, a space or a control character never is: the name goes into
    // a line of the event stream that the shell splits at the commas.
    [[nodiscard]] constexpr bool plausibleName(std::string_view n) noexcept {
        if (n.empty() || n.size() > 64)
            return false;
        for (const char c : n) {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' || c == '-';
            if (!ok)
                return false;
        }
        return true;
    }

    struct SBox {
        int  x = 0, y = 0, w = 0, h = 0;

        bool operator==(const SBox&) const = default;
    };

    // A box of doubles (a monitor's logical box, a rectangle Lua computed) as whole pixels, or
    // nullopt for a coordinate that is not sane or a size under one pixel.
    [[nodiscard]] constexpr std::optional<SBox> boxOf(double x, double y, double w, double h) noexcept {
        if (!sane(x) || !sane(y) || !(w >= 1.0 && w < LIMIT) || !(h >= 1.0 && h < LIMIT))
            return std::nullopt;
        return SBox{floorInt(x), floorInt(y), floorInt(w), floorInt(h)};
    }

    // Lua rounds a monitor's size to the nearest pixel, Hyprland's box may differ by one.
    inline constexpr int TOLERANCE = 2;

    // The rectangle Lua asked to show (layout coordinates) as a rectangle local to monitor `mon`,
    // the form the shell draws in: nullopt when it does not lie within the monitor (give or take
    // TOLERANCE pixels, cut to the monitor then).
    [[nodiscard]] constexpr std::optional<SBox> localRect(double x, double y, double w, double h, const SBox& mon) noexcept {
        const auto rect = boxOf(x, y, w, h);
        if (!rect)
            return std::nullopt;
        const int left = rect->x - mon.x, top = rect->y - mon.y;
        const int right = left + rect->w, bottom = top + rect->h;
        if (left < -TOLERANCE || top < -TOLERANCE || right > mon.w + TOLERANCE || bottom > mon.h + TOLERANCE)
            return std::nullopt;
        const int cutLeft = std::max(left, 0), cutTop = std::max(top, 0);
        const int cutRight = std::min(right, mon.w), cutBottom = std::min(bottom, mon.h);
        if (cutRight - cutLeft < 1 || cutBottom - cutTop < 1)
            return std::nullopt;
        return SBox{cutLeft, cutTop, cutRight - cutLeft, cutBottom - cutTop};
    }
}
