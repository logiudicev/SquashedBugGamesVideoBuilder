// Thumbnails and covers made from the game's own footage: judging which
// frame makes a good one, and composing it. What the designs go by: one clear
// subject that fills much of the frame, set off from what is around it, and a
// few large words at most, readable at the size of a stamp.
//
// Drawn on the CPU, so the same frames give the same picture everywhere.
#pragma once

#include "core/BrandConfig.hpp"
#include "media/Image.hpp"

#include <span>
#include <string>
#include <vector>

namespace tbr::graphics {

/// Each is another idea of what makes someone click, not a variation of one:
/// a comparison between them says something.
enum class ThumbnailDesign {
    BigHit,      ///< The hardest blow, to one side, with large words on the other.
    CloseUp,     ///< The fighters as large as they go, and no words at all.
    TwoMoments,  ///< Two moments of the video either side of a slash.
    WholeFight,  ///< The whole scene, with the game's title over it.
    ClickbaitCircle,  ///< With a wink: red circle, fat arrow, tilted yellow words.
    ClickbaitZoom,    ///< With a wink: a magnifier on the spot "nobody noticed".
};
inline constexpr ThumbnailDesign kThumbnailDesigns[] = {ThumbnailDesign::BigHit, ThumbnailDesign::CloseUp, ThumbnailDesign::TwoMoments,
                                                        ThumbnailDesign::WholeFight, ThumbnailDesign::ClickbaitCircle,
                                                        ThumbnailDesign::ClickbaitZoom};
/// "big-hit", "close-up", "clickbait-circle"...: for file names.
[[nodiscard]] const char* thumbnailDesignId(ThumbnailDesign design);
[[nodiscard]] const char* thumbnailDesignLabel(ThumbnailDesign design);

/// A frame of the video and where its subject is, 0 to 1 across and down.
struct ThumbnailShot {
    media::Image picture;
    float focusX = 0.5f, focusY = 0.55f;
};

/// What was changed by hand on one thumbnail, as steps away from the automatic
/// layout: distances are in widths and heights of the thumbnail.
struct ThumbnailEdit {
    struct Shift {
        float x = 0, y = 0;
        bool operator==(const Shift&) const = default;
    };
    Shift picture[2];                    ///< Of each frame behind it ("Two moments" has two).
    float zoom[2] = {1.0f, 1.0f};        ///< 0.5 to 4, of each frame.
    Shift words;
    float wordsSize = 1.0f;              ///< 0.3 to 2.5
    Shift circle;                        ///< The red circle, or the large one of the magnifier.
    float circleSize = 1.0f;             ///< 0.3 to 2.5
    Shift spot;                          ///< What the magnifier looks at.
    float spotSize = 1.0f;               ///< 0.3 to 2.5; smaller magnifies more.
    Shift arrow;                         ///< The arrow's tail; its tip stays at the circle.
    bool showArrow = true, showCircle = true;
    float brightness = 0.0f;             ///< -1 to 1: half to twice as bright.
    float color = 1.0f;                  ///< 0 (gray) to 2.
    bool operator==(const ThumbnailEdit&) const = default;
};

/// Where the parts of a drawn thumbnail that can be taken hold of are, 0 to 1.
struct ThumbnailHandles {
    struct Part {
        bool shown = false;
        float x = 0, y = 0;                    ///< Its middle.
        float halfWidth = 0, halfHeight = 0;
    };
    Part words, circle, spot, arrow;
};

/// Where the movement between two frames a few apart is, looked for near
/// `nearX` (below 0: anywhere). The picture's middle when nothing moves.
/// Returns how much moves there, 0 to 1: a blow landing against two men circling.
double findFocus(const media::Image& before, const media::Image& after, float nearX, float& x, float& y);

/// How good a thumbnail the frame would make, 0 to 1: sharp and colorful
/// around the subject, the subject standing out from what is around it, and
/// neither dark nor burnt out. Meant for small pictures (about 640 wide).
[[nodiscard]] double judgeFrame(const media::Image& picture, float focusX, float focusY);

/// The words of the clickbait designs when none are typed: another line for
/// each `number`. They tease and claim nothing, so the video can keep the promise.
[[nodiscard]] std::string clickbaitWords(int number);

/// How unlike two frames look, 0 (the same) to 1.
[[nodiscard]] double frameDifference(const media::Image& a, const media::Image& b);

/// Words short enough for a thumbnail out of a longer line, at most `most`
/// words; empty when the line cannot be cut without losing its sense.
[[nodiscard]] std::string thumbnailWords(const std::string& line, int most = 4);

/// `words`: what stands on it, or nothing. TwoMoments needs two shots, the
/// others use the first. Returns an empty image and sets `error` on failure.
[[nodiscard]] media::Image composeThumbnail(ThumbnailDesign design, std::span<const ThumbnailShot> shots, const std::string& words,
                                            const BrandConfig& brand, int width, int height, std::string& error, const ThumbnailEdit& edit = {}, ThumbnailHandles* handles = nullptr);

}  // namespace tbr::graphics
