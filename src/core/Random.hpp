// A small random generator whose output is the same on every compiler and
// system. The standard library's distributions are not, so an edit made
// from a seed on Windows would differ from the same seed on macOS.
#pragma once

#include <cstdint>

namespace tbr {

class Random {
public:
    explicit constexpr Random(std::uint64_t seed) : state_(seed) {}

    /// The next 64 random bits (SplitMix64).
    constexpr std::uint64_t next() {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    /// Uniform in [0, 1), built from the top 53 bits so every value is exact.
    constexpr double unit() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }

    /// Uniform in [low, high).
    constexpr double range(double low, double high) { return low + (high - low) * unit(); }

    /// Uniform whole number in [0, count). `count` must be above zero.
    constexpr std::uint64_t below(std::uint64_t count) {
        // Rejection keeps it exactly uniform for any count.
        const std::uint64_t limit = UINT64_MAX - UINT64_MAX % count;
        std::uint64_t value = next();
        while (value >= limit) value = next();
        return value % count;
    }

private:
    std::uint64_t state_;
};

}  // namespace tbr
