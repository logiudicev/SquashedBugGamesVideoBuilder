#include "core/AutoreleasePool.hpp"
#include "render/Compositor.hpp"

#include "compositor_shaders.hpp"

#include <bx/math.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <cstring>

namespace tbr {
namespace {

// Views run in numeric order. The blur passes must finish before the scene
// samples their result; the output conversion and read-back come last.
// Offsets within a compositor's own block of views (see viewBlock()).
constexpr bgfx::ViewId kViewBlurFirst = 0;   // 0: source into A, then 1..6: three H/V pairs
constexpr int kBlurIterations = 3;
constexpr bgfx::ViewId kViewScene = 9;
constexpr bgfx::ViewId kViewOutput = 10;
constexpr bgfx::ViewId kViewReadback = 11;

// Several compositors draw in one frame (the preview, a second shape beside
// it, the marking window): each gets a block of views of its own, or their
// targets would overwrite one another. View 0 clears the window and 255 is
// the interface, which comes last and shows what the blocks drew.
constexpr int kViewBlocks = 14;  // blocks of Compositor::kViewBlockSize start at 1, 17, ... 209; the last ends at 224
std::mutex viewBlockMutex;
std::array<bool, kViewBlocks> viewBlockUsed{};

int takeViewBlock() {
    const std::lock_guard lock(viewBlockMutex);
    for (int i = 0; i < kViewBlocks; ++i) {
        if (!viewBlockUsed[static_cast<std::size_t>(i)]) {
            viewBlockUsed[static_cast<std::size_t>(i)] = true;
            return i;
        }
    }
    return -1;  // all taken: share the first (pictures may then mix up, but nothing breaks)
}

void giveViewBlock(int block) {
    if (block < 0) return;
    const std::lock_guard lock(viewBlockMutex);
    viewBlockUsed[static_cast<std::size_t>(block)] = false;
}

constexpr std::uint64_t kBlendOver = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                     BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
constexpr std::uint64_t kBlendReplace = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;

constexpr std::uint32_t kClamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

struct Vertex {
    float x, y, u, v;
};

/// IEEE 754 single to half precision (round to nearest; the table's values
/// are small and finite, so only the ordinary cases matter).
std::uint16_t toHalf(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xFF) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0) {
        if (exponent < -10) return static_cast<std::uint16_t>(sign);
        mantissa = (mantissa | 0x800000u) >> (1 - exponent);
        return static_cast<std::uint16_t>(sign | ((mantissa + 0x1000u) >> 13));
    }
    if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7C00u);
    // Adding (not or-ing) lets a mantissa that rounds up carry into the exponent.
    return static_cast<std::uint16_t>(sign | ((static_cast<std::uint32_t>(exponent) << 10) + ((mantissa + 0x1000u) >> 13)));
}

template <typename Handle>
void release(Handle& handle) {
    if (bgfx::isValid(handle)) bgfx::destroy(handle);
    handle = BGFX_INVALID_HANDLE;
}

bgfx::ProgramHandle program(bgfx::ShaderHandle vertex, bgfx::ShaderHandle fragment) {
    if (!bgfx::isValid(vertex) || !bgfx::isValid(fragment)) {
        if (bgfx::isValid(vertex)) bgfx::destroy(vertex);
        if (bgfx::isValid(fragment)) bgfx::destroy(fragment);
        return BGFX_INVALID_HANDLE;
    }
    return bgfx::createProgram(vertex, fragment, true);
}

}  // namespace

Compositor::~Compositor() { shutdown(); }

std::string Compositor::init() {
    if (ready_) return {};
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT)) {
        return "the GPU cannot render to 16-bit float textures";
    }
    if ((caps->supported & BGFX_CAPS_TEXTURE_READ_BACK) == 0 || (caps->supported & BGFX_CAPS_TEXTURE_BLIT) == 0) {
        return "the active graphics backend cannot read pictures back from the GPU";
    }
    // OpenGL stores render targets bottom row first; everything else top first.
    flipTargets_ = caps->originBottomLeft;
    viewBlock_ = takeViewBlock();

    layout_.begin()
        .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .end();

    const bgfx::RendererType::Enum type = bgfx::getRendererType();
    imageProgram_ = program(shaders::vs_quad(type), shaders::fs_image(type));
    blurProgram_ = program(shaders::vs_quad(type), shaders::fs_blur(type));
    copyProgram_ = program(shaders::vs_quad(type), shaders::fs_copy(type));
    textProgram_ = program(shaders::vs_quad(type), shaders::fs_text(type));
    outputProgram_ = program(shaders::vs_quad(type), shaders::fs_output(type));
    overlayProgram_ = program(shaders::vs_quad(type), shaders::fs_overlay(type));
    if (!bgfx::isValid(overlayProgram_) || !bgfx::isValid(imageProgram_) || !bgfx::isValid(blurProgram_) || !bgfx::isValid(copyProgram_) ||
        !bgfx::isValid(textProgram_) || !bgfx::isValid(outputProgram_)) {
        shutdown();
        return std::string("the compositor's shaders are not available for the ") + bgfx::getRendererName(type) +
               " backend";
    }
    sampler_ = bgfx::createUniform("s_tex", bgfx::UniformType::Sampler);
    imageSize_ = bgfx::createUniform("u_imageSize", bgfx::UniformType::Vec4);
    imageParams_ = bgfx::createUniform("u_imageParams", bgfx::UniformType::Vec4);
    imageEffect_ = bgfx::createUniform("u_imageEffect", bgfx::UniformType::Vec4);
    imageTint_ = bgfx::createUniform("u_imageTint", bgfx::UniformType::Vec4);
    imageBounds_ = bgfx::createUniform("u_imageBounds", bgfx::UniformType::Vec4);
    warpFrame_ = bgfx::createUniform("u_warpFrame", bgfx::UniformType::Vec4);
    warp_ = bgfx::createUniform("u_warp", bgfx::UniformType::Vec4);
    warpBreak_ = bgfx::createUniform("u_warpBreak", bgfx::UniformType::Vec4);
    warpRing_ = bgfx::createUniform("u_warpRing", bgfx::UniformType::Vec4);
    warpLook_ = bgfx::createUniform("u_warpLook", bgfx::UniformType::Vec4);
    warpColor_ = bgfx::createUniform("u_warpColor", bgfx::UniformType::Vec4);
    overlay_ = bgfx::createUniform("u_overlay", bgfx::UniformType::Vec4);
    overlayColor_ = bgfx::createUniform("u_overlayColor", bgfx::UniformType::Vec4);
    blurStep_ = bgfx::createUniform("u_blurStep", bgfx::UniformType::Vec4);
    textFill_ = bgfx::createUniform("u_textFill", bgfx::UniformType::Vec4);
    textOutline_ = bgfx::createUniform("u_textOutline", bgfx::UniformType::Vec4);
    textShadow_ = bgfx::createUniform("u_textShadow", bgfx::UniformType::Vec4);
    outputParams_ = bgfx::createUniform("u_outputParams", bgfx::UniformType::Vec4);
    lutSampler_ = bgfx::createUniform("s_lut", bgfx::UniformType::Sampler);
    lutParams_ = bgfx::createUniform("u_lutParams", bgfx::UniformType::Vec4);

    const std::uint8_t whitePixel[4] = {255, 255, 255, 255};
    white_ = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, kClamp | BGFX_SAMPLER_POINT,
                                   bgfx::copy(whitePixel, 4));
    ready_ = true;
    return {};
}

void Compositor::destroyTargets() {
    release(scene_);
    release(output_);
    release(blurA_);
    release(blurB_);
    release(readbackTexture_);
    sceneTexture_ = outputTexture_ = blurTextureA_ = blurTextureB_ = BGFX_INVALID_HANDLE;
    width_ = height_ = 0;
}

void Compositor::shutdown() {
    destroyTargets();
    giveViewBlock(viewBlock_);
    viewBlock_ = -1;
    release(imageProgram_);
    release(blurProgram_);
    release(copyProgram_);
    release(textProgram_);
    release(outputProgram_);
    release(overlayProgram_);
    release(sampler_);
    release(imageSize_);
    release(imageParams_);
    release(imageEffect_);
    release(imageTint_);
    release(imageBounds_);
    release(warpFrame_);
    release(warp_);
    release(warpBreak_);
    release(warpRing_);
    release(warpLook_);
    release(warpColor_);
    release(overlay_);
    release(overlayColor_);
    release(blurStep_);
    release(textFill_);
    release(textOutline_);
    release(textShadow_);
    release(outputParams_);
    release(lutSampler_);
    release(lutParams_);
    release(lut_);
    lutSize_ = 0;
    release(white_);
    ready_ = false;
}

void Compositor::ensureTargets(int width, int height) {
    if (width == width_ && height == height_) return;
    destroyTargets();
    width_ = width;
    height_ = height;
    // The blur works at an eighth of the size: cheaper, and it widens the blur.
    blurWidth_ = std::max(width / 8, 16);
    blurHeight_ = std::max(height / 8, 16);
    const auto w = static_cast<std::uint16_t>(width), h = static_cast<std::uint16_t>(height);
    const auto bw = static_cast<std::uint16_t>(blurWidth_), bh = static_cast<std::uint16_t>(blurHeight_);

    sceneTexture_ = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | kClamp);
    scene_ = bgfx::createFrameBuffer(1, &sceneTexture_, true);
    outputTexture_ = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT | kClamp);
    output_ = bgfx::createFrameBuffer(1, &outputTexture_, true);
    readbackTexture_ = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | kClamp);
    blurTextureA_ = bgfx::createTexture2D(bw, bh, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | kClamp);
    blurA_ = bgfx::createFrameBuffer(1, &blurTextureA_, true);
    blurTextureB_ = bgfx::createTexture2D(bw, bh, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | kClamp);
    blurB_ = bgfx::createFrameBuffer(1, &blurTextureB_, true);
    readback_.resize(static_cast<std::size_t>(width) * height * 4);
}

void Compositor::setGrade(const CubeLut& lut, float strength) {
    clearGrade();
    if (!lut.valid() || !ready_) return;
    const int n = lut.size;
    // A strip of n slices side by side: x = blue * n + red, y = green.
    const bgfx::Memory* memory = bgfx::alloc(static_cast<std::uint32_t>(n * n * n * 4 * sizeof(std::uint16_t)));
    auto* out = reinterpret_cast<std::uint16_t*>(memory->data);
    for (int g = 0; g < n; ++g) {
        for (int b = 0; b < n; ++b) {
            for (int r = 0; r < n; ++r) {
                const float* color = lut.at(r, g, b);
                *out++ = toHalf(color[0]);
                *out++ = toHalf(color[1]);
                *out++ = toHalf(color[2]);
                *out++ = toHalf(1.0f);
            }
        }
    }
    lut_ = bgfx::createTexture2D(static_cast<std::uint16_t>(n * n), static_cast<std::uint16_t>(n), false, 1,
                                 bgfx::TextureFormat::RGBA16F, kClamp, memory);
    lutSize_ = n;
    setGradeStrength(strength);
}

void Compositor::setGradeStrength(float strength) { lutStrength_ = std::clamp(strength, 0.0f, 2.0f); }

void Compositor::clearGrade() {
    release(lut_);
    lutSize_ = 0;
}

GpuImage Compositor::createImage(int width, int height) {
    GpuImage image;
    image.width = width;
    image.height = height;
    image.texture = bgfx::createTexture2D(static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height), false,
                                          1, bgfx::TextureFormat::RGBA8, kClamp);
    return image;
}

void Compositor::updateImage(const GpuImage& target, const media::Image& pixels) {
    if (!target.valid() || pixels.width != target.width || pixels.height != target.height) return;
    bgfx::updateTexture2D(target.texture, 0, 0, 0, 0, static_cast<std::uint16_t>(target.width),
                          static_cast<std::uint16_t>(target.height),
                          bgfx::copy(pixels.pixels.data(), static_cast<std::uint32_t>(pixels.pixels.size())));
}

GpuImage Compositor::createText(const graphics::TextBitmap& bitmap) {
    GpuImage image;
    if (bitmap.empty()) return image;
    image.width = bitmap.width;
    image.height = bitmap.height;
    const std::size_t count = static_cast<std::size_t>(bitmap.width) * bitmap.height;
    const bgfx::Memory* memory = bgfx::alloc(static_cast<std::uint32_t>(count * 4));
    for (std::size_t i = 0; i < count; ++i) {
        memory->data[i * 4 + 0] = bitmap.fill[i];
        memory->data[i * 4 + 1] = bitmap.outline[i];
        memory->data[i * 4 + 2] = bitmap.shadow[i];
        memory->data[i * 4 + 3] = 255;
    }
    image.texture = bgfx::createTexture2D(static_cast<std::uint16_t>(bitmap.width),
                                          static_cast<std::uint16_t>(bitmap.height), false, 1,
                                          bgfx::TextureFormat::RGBA8, kClamp, memory);
    return image;
}

void Compositor::destroy(GpuImage& image) {
    release(image.texture);
    image = {};
}

void Compositor::setOrtho(bgfx::ViewId view, int width, int height) {
    float ortho[16];
    bx::mtxOrtho(ortho, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 0.0f, 1.0f, 0.0f,
                 bgfx::getCaps()->homogeneousDepth);
    bgfx::setViewTransform(view, nullptr, ortho);
    bgfx::setViewRect(view, 0, 0, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
}

void Compositor::quad(RectF target, float u0, float v0, float u1, float v1) {
    bgfx::TransientVertexBuffer buffer;
    bgfx::allocTransientVertexBuffer(&buffer, 6, layout_);
    auto* v = reinterpret_cast<Vertex*>(buffer.data);
    const float x0 = target.x, y0 = target.y, x1 = target.x + target.width, y1 = target.y + target.height;
    v[0] = {x0, y0, u0, v0};
    v[1] = {x1, y0, u1, v0};
    v[2] = {x1, y1, u1, v1};
    v[3] = {x0, y0, u0, v0};
    v[4] = {x1, y1, u1, v1};
    v[5] = {x0, y1, u0, v1};
    bgfx::setVertexBuffer(0, &buffer);
}

void Compositor::begin(int width, int height) {
    ensureTargets(width, height);
    blurUsed_ = false;
    bgfx::setViewName(view(kViewScene), "scene");
    bgfx::setViewFrameBuffer(view(kViewScene), scene_);
    bgfx::setViewClear(view(kViewScene), BGFX_CLEAR_COLOR, 0x000000FF, 1.0f, 0);
    setOrtho(view(kViewScene), width, height);
    bgfx::touch(view(kViewScene));
}

void Compositor::setWarp(const ImageWarp& warp, RectF shown, float aspect, float seed) {
    const float frame[4] = {shown.x, shown.y, shown.width, shown.height};
    const float turn[4] = {warp.roll, warp.rollBlur, warp.zoomBlur, warp.swirl};
    const float broken[4] = {warp.mosaic > 0.0f ? std::max(1.0f, std::round(warp.mosaic)) : 0.0f, warp.tape, warp.shatter, warp.mirror ? 1.0f : 0.0f};
    const float ring[4] = {warp.ringRadius, warp.ringStrength, warp.any() ? aspect : 0.0f, seed};
    const float look[4] = {warp.comic, warp.oneColor, 0.0f, 0.0f};
    const float kept[4] = {warp.kept[0], warp.kept[1], warp.kept[2], 1.0f};
    bgfx::setUniform(warpFrame_, frame);
    bgfx::setUniform(warp_, turn);
    bgfx::setUniform(warpBreak_, broken);
    bgfx::setUniform(warpRing_, ring);
    bgfx::setUniform(warpLook_, look);
    bgfx::setUniform(warpColor_, kept);
}

void Compositor::drawOverlay(FrameOverlay kind, float amount, float seed, RgbaF color) {
    if (amount <= 0.0f || width_ <= 0 || height_ <= 0) return;
    const auto w = static_cast<float>(width_), h = static_cast<float>(height_);
    quad({0, 0, w, h}, 0.0f, 0.0f, 1.0f, 1.0f);
    const float values[4] = {static_cast<float>(kind), std::min(amount, 1.0f), seed, w / h};
    bgfx::setUniform(overlay_, values);
    bgfx::setUniform(overlayColor_, &color.r);
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), overlayProgram_);
}

void Compositor::drawImage(const GpuImage& image, RectF source, RectF target, ImageFilter filter, float opacity,
                           float brightness, const ImageEffect& effect) {
    if (!image.valid() || target.width <= 0 || target.height <= 0) return;
    const float iw = static_cast<float>(image.width), ih = static_cast<float>(image.height);
    quad(target, source.x / iw, source.y / ih, (source.x + source.width) / iw, (source.y + source.height) / ih);
    const float size[4] = {iw, ih, 1.0f / iw, 1.0f / ih};
    const float params[4] = {opacity, brightness, filter == ImageFilter::PixelSharp ? 1.0f : 0.0f, std::clamp(effect.desaturate, -1.0f, 1.0f)};
    // A glitch wins over a plain color split; the shader tells them apart by sign.
    const float glitch = effect.glitch > 0.0f ? effect.glitch : -std::max(effect.colorSplit, 0.0f);
    const float effects[4] = {effect.motionX / iw, effect.motionY / ih, glitch, effect.glitchSeed};
    bgfx::setUniform(imageSize_, size);
    bgfx::setUniform(imageParams_, params);
    // Half a pixel inside the edge: the smooth filter then never blends with what lies beyond it.
    const RectF area = effect.bounds.width > 0 && effect.bounds.height > 0 ? effect.bounds : RectF{0, 0, iw, ih};
    const float bounds[4] = {(area.x + 0.5f) / iw, (area.y + 0.5f) / ih, (area.x + area.width - 0.5f) / iw, (area.y + area.height - 0.5f) / ih};
    bgfx::setUniform(imageEffect_, effects);
    bgfx::setUniform(imageTint_, &effect.tint.r);
    bgfx::setUniform(imageBounds_, bounds);
    setWarp(effect.warp, {source.x / iw, source.y / ih, source.width / iw, source.height / ih}, target.width / target.height, effect.glitchSeed);
    bgfx::setTexture(0, sampler_, image.texture, kClamp);  // bilinear; the shader builds the filter from it
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), imageProgram_);
}

void Compositor::drawBlurredBackground(const GpuImage& image, RectF source, float brightness) {
    if (!image.valid() || blurUsed_) return;
    blurUsed_ = true;
    const RectF whole{0, 0, static_cast<float>(blurWidth_), static_cast<float>(blurHeight_)};
    // Sampling one of our own targets: OpenGL keeps them upside down.
    const float top = flipTargets_ ? 1.0f : 0.0f, bottom = flipTargets_ ? 0.0f : 1.0f;

    // 1. The source, shrunk, into A.
    bgfx::ViewId pass = view(kViewBlurFirst);
    bgfx::setViewFrameBuffer(pass, blurA_);
    bgfx::setViewClear(pass, BGFX_CLEAR_COLOR, 0x000000FF, 1.0f, 0);
    setOrtho(pass, blurWidth_, blurHeight_);
    {
        const float iw = static_cast<float>(image.width), ih = static_cast<float>(image.height);
        quad(whole, source.x / iw, source.y / ih, (source.x + source.width) / iw, (source.y + source.height) / ih);
        const float size[4] = {iw, ih, 1.0f / iw, 1.0f / ih};
        const float params[4] = {1.0f, 1.0f, 0.0f, 0.0f};
        const float noEffect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        bgfx::setUniform(imageSize_, size);
        bgfx::setUniform(imageParams_, params);
        const float bounds[4] = {0.5f / iw, 0.5f / ih, 1.0f - 0.5f / iw, 1.0f - 0.5f / ih};
        bgfx::setUniform(imageEffect_, noEffect);
        bgfx::setUniform(imageTint_, noEffect);
        bgfx::setUniform(imageBounds_, bounds);
        setWarp({}, {0, 0, 1, 1}, 1.0f, 0.0f);
        bgfx::setTexture(0, sampler_, image.texture, kClamp);
        bgfx::setState(kBlendReplace);
        bgfx::submit(pass, imageProgram_);
    }
    // 2. Blur: horizontal A to B, vertical B to A, widening each round.
    for (int i = 0; i < kBlurIterations; ++i) {
        const float spread = static_cast<float>(i + 1);
        for (int half = 0; half < 2; ++half) {
            ++pass;
            bgfx::setViewFrameBuffer(pass, half == 0 ? blurB_ : blurA_);
            bgfx::setViewClear(pass, BGFX_CLEAR_NONE);
            setOrtho(pass, blurWidth_, blurHeight_);
            quad(whole, 0.0f, top, 1.0f, bottom);
            const float step[4] = {half == 0 ? spread / static_cast<float>(blurWidth_) : 0.0f,
                                   half == 1 ? spread / static_cast<float>(blurHeight_) : 0.0f, 0.0f, 0.0f};
            bgfx::setUniform(blurStep_, step);
            bgfx::setTexture(0, sampler_, half == 0 ? blurTextureA_ : blurTextureB_, kClamp);
            bgfx::setState(kBlendReplace);
            bgfx::submit(pass, blurProgram_);
        }
    }
    // 3. The result, enlarged over the whole scene.
    quad({0, 0, static_cast<float>(width_), static_cast<float>(height_)}, 0.0f, top, 1.0f, bottom);
    const float params[4] = {1.0f, brightness, 0.0f, 0.0f};
    bgfx::setUniform(imageParams_, params);
    bgfx::setTexture(0, sampler_, blurTextureA_, kClamp);
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), copyProgram_);
}

void Compositor::drawText(const GpuImage& text, float x, float y, RgbaF fill, RgbaF outline, RgbaF shadow,
                          float opacity, float scale) {
    if (!text.valid()) return;
    const float w = static_cast<float>(text.width), h = static_cast<float>(text.height);
    const bool exact = scale == 1.0f;
    quad({x + w * (1.0f - scale) / 2.0f, y + h * (1.0f - scale) / 2.0f, w * scale, h * scale}, 0.0f, 0.0f, 1.0f, 1.0f);
    const float params[4] = {opacity, 1.0f, 0.0f, 0.0f};
    bgfx::setUniform(imageParams_, params);
    bgfx::setUniform(textFill_, &fill.r);
    bgfx::setUniform(textOutline_, &outline.r);
    bgfx::setUniform(textShadow_, &shadow.r);
    // Text is rasterized for this exact size: at rest it is drawn pixel for
    // pixel. Only while it is being scaled by an animation is it filtered.
    bgfx::setTexture(0, sampler_, text.texture, kClamp | (exact ? BGFX_SAMPLER_POINT : 0u));
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), textProgram_);
}

void Compositor::drawTextPart(const GpuImage& text, float x, float y, float u0, float v0, float u1, float v1,
                              float shiftX, RgbaF fill, RgbaF outline, RgbaF shadow, float opacity) {
    if (!text.valid() || u1 <= u0 || v1 <= v0) return;
    // Whole pixels only, so the part is drawn pixel for pixel like the rest.
    const float w = static_cast<float>(text.width), h = static_cast<float>(text.height);
    const float left = std::round(w * u0), right = std::round(w * u1), top = std::round(h * v0), bottom = std::round(h * v1);
    if (right <= left || bottom <= top) return;
    quad({x + left + std::round(shiftX), y + top, right - left, bottom - top}, left / w, top / h, right / w, bottom / h);
    const float params[4] = {opacity, 1.0f, 0.0f, 0.0f};
    bgfx::setUniform(imageParams_, params);
    bgfx::setUniform(textFill_, &fill.r);
    bgfx::setUniform(textOutline_, &outline.r);
    bgfx::setUniform(textShadow_, &shadow.r);
    bgfx::setTexture(0, sampler_, text.texture, kClamp | BGFX_SAMPLER_POINT);
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), textProgram_);
}

void Compositor::drawFill(RectF target, RgbaF color) {
    quad(target, 0.0f, 0.0f, 1.0f, 1.0f);
    const RgbaF none{0, 0, 0, 0};
    const float params[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    bgfx::setUniform(imageParams_, params);
    // The 1x1 white texture reads as full coverage of the "fill" mask.
    bgfx::setUniform(textFill_, &color.r);
    bgfx::setUniform(textOutline_, &none.r);
    bgfx::setUniform(textShadow_, &none.r);
    bgfx::setTexture(0, sampler_, white_, kClamp | BGFX_SAMPLER_POINT);
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), textProgram_);
}

void Compositor::drawShape(const float (&corners)[8], RgbaF color) {
    bgfx::TransientVertexBuffer buffer;
    bgfx::allocTransientVertexBuffer(&buffer, 6, layout_);
    auto* v = reinterpret_cast<Vertex*>(buffer.data);
    const Vertex a{corners[0], corners[1], 0, 0}, b{corners[2], corners[3], 1, 0}, c{corners[4], corners[5], 1, 1}, d{corners[6], corners[7], 0, 1};
    v[0] = a;
    v[1] = b;
    v[2] = c;
    v[3] = a;
    v[4] = c;
    v[5] = d;
    bgfx::setVertexBuffer(0, &buffer);
    const RgbaF none{0, 0, 0, 0};
    const float params[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    bgfx::setUniform(imageParams_, params);
    bgfx::setUniform(textFill_, &color.r);
    bgfx::setUniform(textOutline_, &none.r);
    bgfx::setUniform(textShadow_, &none.r);
    bgfx::setTexture(0, sampler_, white_, kClamp | BGFX_SAMPLER_POINT);
    bgfx::setState(kBlendOver);
    bgfx::submit(view(kViewScene), textProgram_);
}

bgfx::TextureHandle Compositor::endLive(bool& flipped, std::uint32_t frameSeed) {
    submitOutput(true, frameSeed);
    flipped = flipTargets_;
    return outputTexture_;
}

std::string Compositor::end(media::Image& out, bool dither, std::uint32_t frameSeed) {
    const AutoreleasePool framePool;  // macOS: free this frame's system objects
    submitOutput(dither, frameSeed);
    bgfx::setViewFrameBuffer(view(kViewReadback), BGFX_INVALID_HANDLE);
    bgfx::blit(view(kViewReadback), readbackTexture_, 0, 0, outputTexture_);
    const std::uint32_t readyFrame = bgfx::readTexture(readbackTexture_, readback_.data());
    std::uint32_t frame = bgfx::frame();
    for (int guard = 0; frame < readyFrame && guard < 16; ++guard) frame = bgfx::frame();
    if (frame < readyFrame) return "the GPU did not return the finished frame";

    if (out.width != width_ || out.height != height_) out = media::Image(width_, height_);
    const std::size_t rowBytes = static_cast<std::size_t>(width_) * 4;
    for (int y = 0; y < height_; ++y) {
        // The output target was itself drawn through one more flip on OpenGL,
        // so its rows come back bottom first there.
        const int sourceRow = flipTargets_ ? height_ - 1 - y : y;
        std::memcpy(out.row(y), readback_.data() + static_cast<std::size_t>(sourceRow) * rowBytes, rowBytes);
    }
    return {};
}

void Compositor::submitOutput(bool dither, std::uint32_t frameSeed) {
    const float top = flipTargets_ ? 1.0f : 0.0f, bottom = flipTargets_ ? 0.0f : 1.0f;
    bgfx::setViewName(view(kViewOutput), "output");
    bgfx::setViewFrameBuffer(view(kViewOutput), output_);
    bgfx::setViewClear(view(kViewOutput), BGFX_CLEAR_NONE);
    setOrtho(view(kViewOutput), width_, height_);
    quad({0, 0, static_cast<float>(width_), static_cast<float>(height_)}, 0.0f, top, 1.0f, bottom);
    const float params[4] = {dither ? 1.0f : 0.0f, static_cast<float>(frameSeed % 1024u), 0.0f, 0.0f};
    bgfx::setUniform(outputParams_, params);
    const float lutParams[4] = {static_cast<float>(lutSize_), lutStrength_, 0.0f, 0.0f};
    bgfx::setUniform(lutParams_, lutParams);
    // The sampler must always have a texture, graded or not.
    bgfx::setTexture(1, lutSampler_, lutSize_ > 0 ? lut_ : white_, kClamp);
    bgfx::setTexture(0, sampler_, sceneTexture_, kClamp | BGFX_SAMPLER_POINT);
    bgfx::setState(kBlendReplace);
    bgfx::submit(view(kViewOutput), outputProgram_);
}

}  // namespace tbr
