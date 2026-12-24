// The GPU compositor: builds one finished picture at the exact output size.
//
// Everything is drawn offscreen into a 16-bit float target in linear light
// with premultiplied alpha, then converted to 8-bit display encoding with
// dither and read back. The size of the window or monitor plays no part.
//
// Coordinates are output pixels with the origin at the top left.
#pragma once

#include "core/CubeLut.hpp"
#include "graphics/TextRaster.hpp"
#include "media/Image.hpp"

#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>
#include <vector>

namespace tbr {

struct RectF {
    float x = 0, y = 0, width = 0, height = 0;
};

enum class ImageFilter { Smooth, PixelSharp };

/// A picture on the graphics card.
struct GpuImage {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    int width = 0;
    int height = 0;
    [[nodiscard]] bool valid() const { return bgfx::isValid(texture); }
};

struct RgbaF {
    float r = 1, g = 1, b = 1, a = 1;  ///< Display-encoded color, straight alpha, 0 to 1.
};

/// The picture bent, turned or broken up, for transitions, camera moves and
/// shot effects. Everything at its default leaves it alone.
struct ImageWarp {
    float roll = 0;         ///< Turned about its middle, in radians.
    float rollBlur = 0;     ///< Blur along a turn of this many radians.
    float zoomBlur = 0;     ///< Blur toward the middle, as a part of the distance to it.
    float swirl = 0;        ///< Twisted about its middle, in radians at the center.
    float mosaic = 0;       ///< Square pixels down its height; 0 for none.
    float tape = 0;         ///< A worn video tape, 0 to 1.
    float shatter = 0;      ///< Broken into shards that have flown this far, 0 to 1.
    float ringRadius = 0;   ///< A ring that bends the picture: how wide, in picture heights,
    float ringStrength = 0; ///< and how much it bends.
    float comic = 0;        ///< Printed dots and flat colors, 0 to 1.
    float oneColor = 0;     ///< Black and white but for what is near `kept`, 0 to 1.
    bool mirror = false;    ///< Beyond the picture's edge lies its reflection, not its last pixels.
    float kept[3] = {1, 0, 0};
    [[nodiscard]] bool any() const {
        return roll != 0 || rollBlur != 0 || zoomBlur != 0 || swirl != 0 || mosaic > 0 || tape > 0 || shatter > 0 || ringStrength > 0 || comic > 0 ||
               oneColor > 0 || mirror;
    }
};

/// Effects drawn over the whole frame.
enum class FrameOverlay { SpeedLines = 1, Edges, Splatter, LightLeak };

/// Optional effects for drawImage, used by transitions.
struct ImageEffect {
    float motionX = 0, motionY = 0;  ///< Motion blur, as a streak length in source pixels.
    float glitch = 0;                ///< 0 (none) to 1 (strongest).
    float colorSplit = 0;            ///< 0 (none) to 1: the color channels pulled apart sideways, nothing else.
    float glitchSeed = 0;            ///< Changes the glitch pattern; vary it per frame.
    float desaturate = 0;            ///< 0 (full color) to 1 (gray); below 0 makes colors stronger.
    RgbaF tint{0, 0, 0, 0};          ///< A display color; `a` is how far the picture takes it on (its own alpha is kept).
    /// The part of the picture that may be read, in its pixels; no width means
    /// all of it. A slide or a blur that reaches past it repeats its edge.
    RectF bounds{0, 0, 0, 0};
    ImageWarp warp;
};

class Compositor {
public:
    Compositor() = default;
    ~Compositor();
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    /// Requires an initialized GpuDevice. Returns an empty string or the reason.
    [[nodiscard]] std::string init();
    void shutdown();

    // --- pictures -----------------------------------------------------------
    /// Creates a texture that can be updated every frame (for video).
    [[nodiscard]] GpuImage createImage(int width, int height);
    /// Replaces the contents; the image must have the same size.
    void updateImage(const GpuImage& target, const media::Image& pixels);
    /// Packs a text bitmap's three masks into one texture.
    [[nodiscard]] GpuImage createText(const graphics::TextBitmap& bitmap);
    void destroy(GpuImage& image);

    // --- color grade ---------------------------------------------------------
    /// Applies `lut` to every following frame, blended by `strength`
    /// (0 to 1; up to 2 goes past the table, for a stronger look).
    /// The grade acts on the finished picture, text and logos included.
    void setGrade(const CubeLut& lut, float strength = 1.0f);
    void setGradeStrength(float strength);
    void clearGrade();

    // --- one output frame ---------------------------------------------------
    /// Starts a frame of the given size, cleared to opaque black.
    void begin(int width, int height);

    /// Draws the part `source` (in source pixels) of `image` into `target`.
    /// `source` may reach beyond the picture: the edge pixels are repeated.
    void drawImage(const GpuImage& image, RectF source, RectF target, ImageFilter filter, float opacity = 1.0f,
                   float brightness = 1.0f, const ImageEffect& effect = {});

    /// Fills the whole frame with a blurred copy of the part `source` of
    /// `image`, scaled to cover. `brightness` below 1 darkens it. Call before
    /// drawing the sharp picture on top. At most once per frame.
    void drawBlurredBackground(const GpuImage& image, RectF source, float brightness);

    /// Draws text made by createText with its top-left corner at (x, y).
    /// `scale` enlarges or shrinks it about its center, for animation; at 1
    /// the text is drawn pixel for pixel as it was rasterized.
    void drawText(const GpuImage& text, float x, float y, RgbaF fill, RgbaF outline, RgbaF shadow,
                  float opacity = 1.0f, float scale = 1.0f);

    /// Draws only part of a text: the rectangle from (u0, v0) to (u1, v1),
    /// given as fractions of its picture, moved sideways by `shiftX` pixels
    /// from where it would normally sit. For reveals and tearing effects.
    void drawTextPart(const GpuImage& text, float x, float y, float u0, float v0, float u1, float v1, float shiftX,
                      RgbaF fill, RgbaF outline, RgbaF shadow, float opacity = 1.0f);

    /// Draws an effect over the whole frame, `amount` 0 to 1. `seed` picks the
    /// pattern; for a light leak it is how far the light has crossed, 0 to 1.
    void drawOverlay(FrameOverlay kind, float amount, float seed, RgbaF color);
    /// Fills a rectangle with a color (for bars, fades and the end card).
    void drawFill(RectF target, RgbaF color);
    /// Fills a convex four-cornered shape, corners in order (x0, y0, x1, y1, ...):
    /// slanted bands, torn edges.
    void drawShape(const float (&corners)[8], RgbaF color);

    /// Finishes the frame and reads it back as 8-bit RGBA. `dither` should be
    /// on except in tests that compare exact values. `frameSeed` varies the
    /// dither pattern from frame to frame.
    [[nodiscard]] std::string end(media::Image& out, bool dither = true, std::uint32_t frameSeed = 0);

    /// Finishes the frame without reading it back and returns the texture
    /// holding the result, for showing in the interface during the same GPU
    /// frame. `flipped` is true when the texture's first row is the bottom of
    /// the picture (OpenGL). Never blocks.
    [[nodiscard]] bgfx::TextureHandle endLive(bool& flipped, std::uint32_t frameSeed = 0);

private:
    /// The bgfx view for one of this compositor's passes, in its own block.
    static constexpr int kViewBlockSize = 16;
    [[nodiscard]] bgfx::ViewId view(bgfx::ViewId offset) const {
        return static_cast<bgfx::ViewId>(1 + kViewBlockSize * (viewBlock_ < 0 ? 0 : viewBlock_) + offset);
    }
    int viewBlock_ = -1;
    void setWarp(const ImageWarp& warp, RectF shown, float aspect, float seed);
    void submitOutput(bool dither, std::uint32_t frameSeed);
    void ensureTargets(int width, int height);
    void destroyTargets();
    void quad(RectF target, float u0, float v0, float u1, float v1);
    void setOrtho(bgfx::ViewId view, int width, int height);

    bool ready_ = false;
    int width_ = 0, height_ = 0, blurWidth_ = 0, blurHeight_ = 0;
    bool blurUsed_ = false;
    bool flipTargets_ = false;

    bgfx::VertexLayout layout_;
    bgfx::ProgramHandle imageProgram_ = BGFX_INVALID_HANDLE, blurProgram_ = BGFX_INVALID_HANDLE,
                        copyProgram_ = BGFX_INVALID_HANDLE, textProgram_ = BGFX_INVALID_HANDLE,
                        outputProgram_ = BGFX_INVALID_HANDLE, overlayProgram_ = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle sampler_ = BGFX_INVALID_HANDLE, imageSize_ = BGFX_INVALID_HANDLE,
                        imageParams_ = BGFX_INVALID_HANDLE, imageEffect_ = BGFX_INVALID_HANDLE, imageTint_ = BGFX_INVALID_HANDLE, imageBounds_ = BGFX_INVALID_HANDLE,
                        warpFrame_ = BGFX_INVALID_HANDLE, warp_ = BGFX_INVALID_HANDLE, warpBreak_ = BGFX_INVALID_HANDLE, warpRing_ = BGFX_INVALID_HANDLE,
                        warpLook_ = BGFX_INVALID_HANDLE, warpColor_ = BGFX_INVALID_HANDLE, overlay_ = BGFX_INVALID_HANDLE, overlayColor_ = BGFX_INVALID_HANDLE,
                        blurStep_ = BGFX_INVALID_HANDLE,
                        textFill_ = BGFX_INVALID_HANDLE, textOutline_ = BGFX_INVALID_HANDLE,
                        textShadow_ = BGFX_INVALID_HANDLE, outputParams_ = BGFX_INVALID_HANDLE,
                        lutSampler_ = BGFX_INVALID_HANDLE, lutParams_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle white_ = BGFX_INVALID_HANDLE, lut_ = BGFX_INVALID_HANDLE;
    int lutSize_ = 0;
    float lutStrength_ = 1.0f;

    bgfx::TextureHandle sceneTexture_ = BGFX_INVALID_HANDLE, outputTexture_ = BGFX_INVALID_HANDLE,
                        readbackTexture_ = BGFX_INVALID_HANDLE, blurTextureA_ = BGFX_INVALID_HANDLE,
                        blurTextureB_ = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle scene_ = BGFX_INVALID_HANDLE, output_ = BGFX_INVALID_HANDLE,
                            blurA_ = BGFX_INVALID_HANDLE, blurB_ = BGFX_INVALID_HANDLE;
    std::vector<std::uint8_t> readback_;
};

}  // namespace tbr
