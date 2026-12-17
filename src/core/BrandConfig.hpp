// The global brand profile: logos, calls to action, colors and fonts that
// every project inherits. Stored as JSON (see config/brand_config.json).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tbr {

/// 8-bit sRGB color with straight (non-premultiplied) alpha.
struct Color {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
    constexpr bool operator==(const Color&) const = default;
};

/// Parses "#RRGGBB" or "#RRGGBBAA" (the leading '#' is required).
[[nodiscard]] std::optional<Color> parseHexColor(std::string_view text);

/// Formats as "#RRGGBB", or "#RRGGBBAA" when the color is not opaque.
[[nodiscard]] std::string toHexColor(Color color);

struct PlatformBadge {
    std::string id;               ///< "steam", "windows", "linux", "macos", ...
    std::string label;            ///< Text used when the image is missing.
    std::filesystem::path image;  ///< Absolute after loading; may be empty.
    bool operator==(const PlatformBadge&) const = default;
};

struct BrandConfig {
    static constexpr int kSchemaVersion = 1;

    std::string studioName;
    std::filesystem::path studioLogo;
    std::string gameTitle;
    std::filesystem::path gameLogo;
    std::string tagline;

    std::vector<std::string> callsToAction{"WISHLIST NOW ON STEAM", "COMING SOON", "PLAY THE DEMO"};
    std::size_t defaultCallToAction = 0;
    std::vector<std::string> featureCallouts;
    std::vector<PlatformBadge> platformBadges;

    Color primary{0xC8, 0x10, 0x2E, 0xFF};
    Color secondary{0xF2, 0xA9, 0x00, 0xFF};
    Color text{0xFF, 0xFF, 0xFF, 0xFF};
    Color shadow{0x00, 0x00, 0x00, 0xFF};

    std::filesystem::path displayFont;  ///< Titles and slams.
    std::filesystem::path bodyFont;     ///< Callouts and small print.
    std::filesystem::path defaultLut;   ///< Optional .cube grade; may be empty.

    /// Optional pictures behind the end card and the studio's opening card.
    /// Empty: the end card sits on the blurred key art or last shot, and the
    /// studio card on black.
    std::filesystem::path endCardBackground;
    std::filesystem::path studioCardBackground;

    /// The studio's own stock sounds, used in every project in place of the
    /// built-in effects. A project's own sounds come before these.
    std::vector<std::filesystem::path> whooshSounds, impactSounds, riserSounds;

    double endCardHoldSeconds = 3.5;
    std::string legalLine;

    /// An optional card that opens a trailer before the studio's: a content
    /// notice ("Contains intense violence and blood") and the game's rating
    /// picture, both your own. Shown only when one of the two is set.
    std::string noticeText;
    std::filesystem::path noticeImage;
    double noticeSeconds = 3.0;
    [[nodiscard]] bool hasNotice() const { return !noticeText.empty() || !noticeImage.empty(); }

    /// What exported file names start with. Empty: the initials of the game's
    /// title ("Titans: Blood Rage" gives "TBR").
    std::string filePrefix;

    bool operator==(const BrandConfig&) const = default;
};

/// The start of every exported file's name: `filePrefix` if set, otherwise
/// the initials of the game's title, otherwise "video". Only letters, digits,
/// '-' and '_' are kept.
[[nodiscard]] std::string exportPrefix(const BrandConfig& config);

struct BrandLoadResult {
    std::optional<BrandConfig> config;  ///< Empty when the file could not be used at all.
    std::string error;                  ///< Why `config` is empty.
    std::vector<std::string> warnings;  ///< Usable, but worth fixing (missing logo, ...).

    [[nodiscard]] bool ok() const { return config.has_value(); }
};

/// Reads and validates a brand profile. Relative paths inside the file are
/// resolved against the directory that contains it, so the profile can be
/// moved together with its assets.
[[nodiscard]] BrandLoadResult loadBrandConfig(const std::filesystem::path& file);

/// Same as loadBrandConfig, from text already in memory. `baseDir` is used to
/// resolve relative paths.
[[nodiscard]] BrandLoadResult parseBrandConfig(std::string_view json, const std::filesystem::path& baseDir);

/// Writes the profile back as formatted JSON, with asset paths made relative
/// to the file's directory where possible. Returns an error message on failure.
[[nodiscard]] std::optional<std::string> saveBrandConfig(const BrandConfig& config,
                                                         const std::filesystem::path& file);

}  // namespace tbr
