// Where each platform draws its own interface over a video, so that text and
// logos can be kept clear of it. The numbers are data (config/safe_zones.json),
// because the apps change their layouts.
#pragma once

#include "core/OutputPreset.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace tbr {

/// Margins as fractions of the frame's width (left, right) or height (top, bottom).
struct Margins {
    double top = 0, bottom = 0, left = 0, right = 0;
    bool operator==(const Margins&) const = default;
};

struct PlatformZone {
    std::string platform;   ///< "TikTok", "Instagram Reels", ...
    AspectClass aspect = AspectClass::Vertical9x16;
    Margins covered;        ///< The parts of the frame the app's interface covers.
    std::string checked;    ///< When these numbers were last checked, e.g. "2026-11". Empty if never.
    bool operator==(const PlatformZone&) const = default;
};

struct SafeZones {
    std::vector<PlatformZone> platforms;

    /// The margins that keep text clear of every listed platform for this
    /// shape, and never less than the ordinary title-safe margin.
    [[nodiscard]] Margins textMargins(AspectClass aspect) const;

    /// The built-in table, used when no file is given or it cannot be read.
    [[nodiscard]] static SafeZones defaults();
};

struct SafeZonesResult {
    SafeZones zones;      ///< The defaults when the file could not be used.
    std::string warning;  ///< Why the file was not used; empty when it was.
};

[[nodiscard]] SafeZonesResult loadSafeZones(const std::filesystem::path& file);
[[nodiscard]] std::string safeZonesToJson(const SafeZones& zones);

}  // namespace tbr
