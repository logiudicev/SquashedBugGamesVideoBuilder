// Exact integer time for the whole pipeline.
//
// One tick is one "flick": 1/705,600,000 of a second. That unit divides evenly
// into every frame rate we care about (24, 25, 30, 50, 60, 120 and their NTSC
// 1000/1001 variants) and into 44.1 kHz and 48 kHz audio sample periods, so
// neither picture nor sound ever accumulates rounding drift.
#pragma once

#include <compare>
#include <cstdint>
#include <numeric>

namespace tbr {

using Ticks = std::int64_t;

inline constexpr Ticks kTicksPerSecond = 705'600'000;

/// A point on, or a length of, the timeline. Never stored as floating point.
class Time {
public:
    constexpr Time() = default;
    constexpr explicit Time(Ticks ticks) : ticks_(ticks) {}

    [[nodiscard]] static constexpr Time fromSeconds(std::int64_t wholeSeconds) {
        return Time{wholeSeconds * kTicksPerSecond};
    }
    /// Rounds to the nearest tick. Only for values that arrive as floating
    /// point from outside (UI drags, container metadata); never for maths.
    [[nodiscard]] static constexpr Time fromSecondsRounded(double seconds) {
        const double scaled = seconds * static_cast<double>(kTicksPerSecond);
        return Time{static_cast<Ticks>(scaled < 0 ? scaled - 0.5 : scaled + 0.5)};
    }

    [[nodiscard]] constexpr Ticks ticks() const { return ticks_; }
    /// For display and for handing to APIs that want seconds. Not for maths.
    [[nodiscard]] constexpr double seconds() const {
        return static_cast<double>(ticks_) / static_cast<double>(kTicksPerSecond);
    }

    constexpr auto operator<=>(const Time&) const = default;

    constexpr Time& operator+=(Time o) { ticks_ += o.ticks_; return *this; }
    constexpr Time& operator-=(Time o) { ticks_ -= o.ticks_; return *this; }
    [[nodiscard]] friend constexpr Time operator+(Time a, Time b) { return Time{a.ticks_ + b.ticks_}; }
    [[nodiscard]] friend constexpr Time operator-(Time a, Time b) { return Time{a.ticks_ - b.ticks_}; }
    [[nodiscard]] friend constexpr Time operator*(Time a, std::int64_t n) { return Time{a.ticks_ * n}; }
    [[nodiscard]] friend constexpr Time operator*(std::int64_t n, Time a) { return Time{a.ticks_ * n}; }
    [[nodiscard]] constexpr Time operator-() const { return Time{-ticks_}; }

private:
    Ticks ticks_ = 0;
};

/// Floor division that is correct for negative numerators.
[[nodiscard]] constexpr std::int64_t floorDiv(std::int64_t a, std::int64_t b) {
    const std::int64_t q = a / b;
    return ((a % b != 0) && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/// A rate expressed as a fraction per second: 60/1 for 60 fps,
/// 60000/1001 for 59.94 fps, 48000/1 for 48 kHz audio.
struct Rate {
    std::int64_t num = 60;
    std::int64_t den = 1;

    constexpr bool operator==(const Rate&) const = default;

    [[nodiscard]] constexpr bool valid() const { return num > 0 && den > 0; }

    /// True when one period of this rate is a whole number of ticks. Only
    /// exact rates may be used for a timeline or an export.
    [[nodiscard]] constexpr bool exact() const {
        return valid() && (kTicksPerSecond * den) % num == 0;
    }

    /// Length of one frame (or one audio sample). Requires exact().
    [[nodiscard]] constexpr Time period() const { return Time{kTicksPerSecond * den / num}; }

    /// Start time of frame (or sample) `index`. Requires exact().
    [[nodiscard]] constexpr Time timeOf(std::int64_t index) const { return period() * index; }

    /// Index of the frame (or sample) that contains `t`. Requires exact().
    [[nodiscard]] constexpr std::int64_t indexAt(Time t) const {
        return floorDiv(t.ticks(), period().ticks());
    }

    /// `t` moved back to the start of the frame that contains it.
    [[nodiscard]] constexpr Time snapDown(Time t) const { return timeOf(indexAt(t)); }

    /// `t` moved to the closest frame boundary (ties go to the later frame).
    [[nodiscard]] constexpr Time snapNearest(Time t) const {
        const Ticks p = period().ticks();
        return Time{floorDiv(t.ticks() + p / 2, p) * p};
    }

    [[nodiscard]] constexpr double perSecond() const {
        return static_cast<double>(num) / static_cast<double>(den);
    }

    [[nodiscard]] constexpr Rate reduced() const {
        const std::int64_t g = std::gcd(num, den);
        return g > 1 ? Rate{num / g, den / g} : *this;
    }
};

namespace rates {
inline constexpr Rate fps24{24, 1};
inline constexpr Rate fps23_976{24000, 1001};
inline constexpr Rate fps25{25, 1};
inline constexpr Rate fps30{30, 1};
inline constexpr Rate fps29_97{30000, 1001};
inline constexpr Rate fps50{50, 1};
inline constexpr Rate fps60{60, 1};
inline constexpr Rate fps59_94{60000, 1001};
inline constexpr Rate fps120{120, 1};
inline constexpr Rate audio44k1{44100, 1};
inline constexpr Rate audio48k{48000, 1};
}  // namespace rates

// The guarantees the rest of the code relies on, checked at compile time.
static_assert(rates::fps24.exact() && rates::fps23_976.exact() && rates::fps25.exact());
static_assert(rates::fps30.exact() && rates::fps29_97.exact() && rates::fps50.exact());
static_assert(rates::fps60.exact() && rates::fps59_94.exact() && rates::fps120.exact());
static_assert(rates::audio44k1.exact() && rates::audio48k.exact());
// One 60 fps frame is exactly 800 samples of 48 kHz audio.
static_assert(rates::fps60.period() == rates::audio48k.period() * 800);

}  // namespace tbr
