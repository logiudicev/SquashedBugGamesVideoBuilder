#include "render/ProjectRenderer.hpp"

#include "audio/Mastering.hpp"
#include "audio/SfxSynth.hpp"
#include "core/CubeLut.hpp"
#include "core/FramingMath.hpp"
#include "core/PathText.hpp"
#include "graphics/TextRaster.hpp"
#include "media/AudioReader.hpp"
#include "media/ImageFile.hpp"
#include "media/VideoReader.hpp"
#include "render/Compositor.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace tbr {
namespace {

using media::kAudioChannels;
using media::kAudioRate;

RgbaF toRgba(Color c, float alpha = 1.0f) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f * alpha};
}

float decibelsToGain(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }

/// Smooth start and stop: 0 at 0, 1 at 1, zero slope at both ends.
float ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// One capture file, opened once and reused by every clip that shows it.
struct SourcePlayer {
    const ProjectSource* source = nullptr;
    media::MediaInfo info;
    std::unique_ptr<media::ConformedVideo> video;
    std::unique_ptr<media::AudioReader> audio;
    media::FrameConverter converter;
    media::Image pixels;
    GpuImage gpu;
    Time uploadedTime{-1};
    bool uploaded = false;
    Time lastTarget{-1};
    const Clip* activeClip = nullptr;
    const Clip* audioClip = nullptr;
};

struct TextKey {
    std::string text, font;
    int sizeMilli = 0;
    bool outline = false;
    auto operator<=>(const TextKey&) const = default;
};

struct TextEntry {
    graphics::TextBitmap metrics;  // masks released after upload
    GpuImage gpu;
};

class Renderer {
public:
    Renderer(const Project& project, const BrandConfig& brand, const RenderOptions& options, RenderReport& report)
        : project_(project), brand_(brand), options_(options), report_(report) {}

    ~Renderer() {
        for (auto& [id, player] : players_) compositor_.destroy(player.gpu);
        for (auto& [key, entry] : texts_) compositor_.destroy(entry.gpu);
        compositor_.destroy(studioLogo_);
        compositor_.destroy(gameLogo_);
        compositor_.shutdown();
    }

    std::string prepare() {
        cut_ = options_.cutId.empty() ? (project_.cuts.empty() ? nullptr : &project_.cuts.front())
                                      : project_.findCut(options_.cutId);
        if (!cut_) {
            return options_.cutId.empty() ? "the project has no cuts" : "the project has no cut named \"" + options_.cutId + "\"";
        }
        if (const std::string problem = validateProject(project_); !problem.empty()) return problem;
        if (cut_->totalFrames() <= 0) return "the cut \"" + cut_->id + "\" is empty";
        if (std::string error = compositor_.init(); !error.empty()) return error;

        width_ = options_.preset.width;
        height_ = options_.preset.height;
        // Every size below is in "units": 1/1080 of the frame's shorter side,
        // so a layout looks the same in every format and at every resolution.
        unit_ = static_cast<float>(std::min(width_, height_)) / 1080.0f;

        // Open only the sources this cut uses.
        for (const Clip& clip : cut_->clips) {
            if (players_.contains(clip.source)) continue;
            const ProjectSource* source = project_.findSource(clip.source);
            const media::ProbeResult probed = media::probe(source->file);
            if (!probed.ok()) return probed.error;
            SourcePlayer& player = players_[clip.source];
            player.source = source;
            player.info = *probed.info;
            if (!player.info.video) return pathToUtf8(source->file) + ": the file has no video";
            if (source->colorMatrix == ColorOverride::BT709) player.info.video->matrix = media::ColorMatrix::BT709;
            if (source->colorMatrix == ColorOverride::BT601) player.info.video->matrix = media::ColorMatrix::BT601;
            if (source->colorRange == RangeOverride::Limited) player.info.video->range = media::ColorRange::Limited;
            if (source->colorRange == RangeOverride::Full) player.info.video->range = media::ColorRange::Full;
            std::string error;
            std::unique_ptr<media::VideoReader> reader = media::VideoReader::open(player.info, error);
            if (!reader) return error;
            player.video = std::make_unique<media::ConformedVideo>(std::move(reader), project_.frameRate);
            const int w = player.info.video->width, h = player.info.video->height;
            player.pixels = media::Image(w, h);
            player.gpu = compositor_.createImage(w, h);
            if (player.info.audio) {
                player.audio = media::AudioReader::open(player.info, error);
                if (!player.audio) return error;
            }
        }
        if (!project_.music.empty()) {
            const media::ProbeResult probed = media::probe(project_.music);
            if (!probed.ok()) return probed.error;
            std::string error;
            music_ = media::AudioReader::open(*probed.info, error);
            if (!music_) return error;
        }
        if (!brand_.defaultLut.empty()) {
            const CubeLutResult lut = loadCubeLut(brand_.defaultLut);
            if (lut.ok()) {
                compositor_.setGrade(*lut.lut);
            } else {
                report_.warnings.push_back("Colour grade not applied: " + lut.error);
            }
        }
        studioLogo_ = loadLogo(brand_.studioLogo, "Studio logo");
        gameLogo_ = loadLogo(brand_.gameLogo, "Game logo");
        return {};
    }

    std::int64_t totalFrames() const { return cut_->totalFrames(); }

    /// Draws timeline frame `frame` and reads it back.
    std::string drawFrame(std::int64_t frame, media::Image& out) {
        if (std::string error = compose(frame); !error.empty()) return error;
        return compositor_.end(out, true, static_cast<std::uint32_t>(frame));
    }

    std::string drawFrameLive(std::int64_t frame, bgfx::TextureHandle& texture, bool& flipped) {
        if (std::string error = compose(frame); !error.empty()) return error;
        texture = compositor_.endLive(flipped, static_cast<std::uint32_t>(frame));
        return {};
    }

    std::string compose(std::int64_t frame) {
        compositor_.begin(width_, height_);
        const std::int64_t body = cut_->bodyFrames();
        if (frame < body) {
            if (const Clip* clip = cut_->clipAt(frame)) {
                if (std::string error = drawClip(*clip, frame); !error.empty()) return error;
            }
            for (const Overlay& overlay : cut_->overlays) {
                if (frame >= overlay.timelineFrame && frame < overlay.endFrame()) drawOverlay(overlay, frame);
            }
        } else if (cut_->endCard.enabled) {
            drawEndCard(frame - body);
        }
        return {};
    }

    /// Mixes the sound for timeline frame `frame` into `out` (interleaved
    /// stereo): music, the clips' own sound and the trailer effects, with the
    /// music dipping under the effects. Mastering is applied by renderCut.
    std::string mixAudio(std::int64_t frame, std::vector<float>& out) {
        const std::int64_t begin = audioIndexOfFrame(frame), end = audioIndexOfFrame(frame + 1);
        const auto count = static_cast<std::size_t>(end - begin);
        out.assign(count * kAudioChannels, 0.0f);
        scratch_.resize(count * kAudioChannels);
        musicMix_.assign(count * kAudioChannels, 0.0f);
        effectsMix_.assign(count * kAudioChannels, 0.0f);
        if (frame != nextAudioFrame_) {
            // Not continuing from the previous call: reposition everything.
            if (music_ && !music_->seek(kAudioRate.indexAt(project_.musicIn) + begin)) return music_->error();
            for (auto& [id, player] : players_) player.audioClip = nullptr;
            duckLevel_ = 0.0f;
        }
        nextAudioFrame_ = frame + 1;

        if (music_) {
            const std::size_t got = music_->read(scratch_.data(), count);
            if (!music_->error().empty()) return music_->error();
            const float gain = decibelsToGain(project_.musicGainDb);
            // The music fades over the last second and a half rather than stopping dead.
            const std::int64_t last = audioIndexOfFrame(cut_->totalFrames());
            constexpr std::int64_t kFadeOut = 72000;
            for (std::size_t i = 0; i < got; ++i) {
                const std::int64_t remaining = last - (begin + static_cast<std::int64_t>(i));
                const float fade = remaining >= kFadeOut ? 1.0f : std::max(0.0f, static_cast<float>(remaining) / kFadeOut);
                musicMix_[i * 2] = scratch_[i * 2] * gain * fade * fade;
                musicMix_[i * 2 + 1] = scratch_[i * 2 + 1] * gain * fade * fade;
            }
        }
        const Clip* clip = frame < cut_->bodyFrames() ? cut_->clipAt(frame) : nullptr;
        if (clip && !clip->gameAudioMuted) {
            SourcePlayer& player = players_.at(clip->source);
            if (player.audio) {
                const std::int64_t clipBegin = audioIndexOfFrame(clip->timelineFrame);
                const std::int64_t clipEnd = audioIndexOfFrame(clip->endFrame());
                if (player.audioClip != clip) {
                    // Sound always plays at normal speed from the clip's in-point.
                    const std::int64_t sourceIndex = kAudioRate.indexAt(clip->sourceIn) + (begin - clipBegin);
                    if (!player.audio->seek(sourceIndex)) return player.audio->error();
                    player.audioClip = clip;
                }
                const std::size_t got = player.audio->read(scratch_.data(), count);
                if (!player.audio->error().empty()) return player.audio->error();
                const float gain = decibelsToGain(clip->gameAudioGainDb);
                // A 5 ms fade at each end of the clip prevents clicks at cuts.
                constexpr std::int64_t kFade = 240;
                for (std::size_t i = 0; i < got; ++i) {
                    const std::int64_t at = begin + static_cast<std::int64_t>(i);
                    const float edge = static_cast<float>(std::min(at - clipBegin, clipEnd - 1 - at)) / kFade;
                    const float g = gain * std::clamp(edge, 0.0f, 1.0f);
                    out[i * 2] += scratch_[i * 2] * g;
                    out[i * 2 + 1] += scratch_[i * 2 + 1] * g;
                }
            }
        }
        // Trailer effects: each is placed by its anchor (see SfxKind).
        for (std::size_t e = 0; e < cut_->soundEffects.size(); ++e) {
            const SoundEffect& effect = cut_->soundEffects[e];
            const audio::SfxSound& sound = effectSound(e);
            const std::int64_t start = audioIndexOfFrame(effect.timelineFrame) - sound.anchor;
            const std::int64_t from = std::max(begin, start), to = std::min(end, start + sound.frames());
            const float gain = decibelsToGain(effect.gainDb);
            for (std::int64_t at = from; at < to; ++at) {
                const auto in = static_cast<std::size_t>(at - start), o = static_cast<std::size_t>(at - begin);
                effectsMix_[o * 2] += sound.samples[in * 2] * gain;
                effectsMix_[o * 2 + 1] += sound.samples[in * 2 + 1] * gain;
            }
        }
        // Ducking: the music drops by up to 6 dB while an effect sounds, fast
        // down (5 ms) and gently back (300 ms), so impacts cut through.
        constexpr float kAttack = 1.0f / 240.0f, kRelease = 1.0f / 14400.0f;
        for (std::size_t i = 0; i < count; ++i) {
            const float level = std::max(std::fabs(effectsMix_[i * 2]), std::fabs(effectsMix_[i * 2 + 1]));
            duckLevel_ += (level - duckLevel_) * (level > duckLevel_ ? kAttack : kRelease);
            const float duck = 1.0f - 0.5f * std::min(1.0f, duckLevel_ / 0.25f);
            out[i * 2] += musicMix_[i * 2] * duck + effectsMix_[i * 2];
            out[i * 2 + 1] += musicMix_[i * 2 + 1] * duck + effectsMix_[i * 2 + 1];
        }
        // For the preview, which is not mastered: keep the sum in range.
        // Export replaces this with loudness normalisation and a limiter.
        for (float& sample : out) sample = std::clamp(sample, -4.0f, 4.0f);
        return {};
    }

private:
    std::int64_t audioIndexOfFrame(std::int64_t frame) const { return kAudioRate.indexAt(project_.frameRate.timeOf(frame)); }

    const audio::SfxSound& effectSound(std::size_t index) {
        auto it = effectSounds_.find(index);
        if (it == effectSounds_.end()) {
            // A different variation per effect, but always the same for the same id.
            std::uint64_t variation = 0;
            for (const char c : cut_->soundEffects[index].id) variation = variation * 131 + static_cast<unsigned char>(c);
            it = effectSounds_.emplace(index, audio::synthesize(cut_->soundEffects[index].kind, variation)).first;
        }
        return it->second;
    }

    GpuImage loadLogo(const std::filesystem::path& file, const char* what) {
        if (file.empty()) return {};
        std::string error;
        const media::Image image = media::loadImage(file, error);
        if (image.empty()) {
            report_.warnings.push_back(std::string(what) + " not used: " + error);
            return {};
        }
        GpuImage gpu = compositor_.createImage(image.width, image.height);
        compositor_.updateImage(gpu, image);
        return gpu;
    }

    /// The source time shown at timeline frame `frame` of `clip`.
    Time sourceTimeAt(const Clip& clip, const SourcePlayer& player, std::int64_t frame) const {
        Time step = project_.frameRate.period();
        // A source within 0.2 % of the project rate (59.94 in a 60 project)
        // is played frame for frame instead of repeating one frame every 17 s.
        const Rate sourceRate = player.info.video->averageRate;
        if (sourceRate.valid() && !player.info.video->variableFrameRate) {
            const double ratio = sourceRate.perSecond() / project_.frameRate.perSecond();
            if (std::fabs(ratio - 1.0) < 0.002 && sourceRate.exact()) step = sourceRate.period();
        }
        const double offset = static_cast<double>(frame - clip.timelineFrame) * static_cast<double>(step.ticks()) * clip.speed;
        return clip.sourceIn + Time{static_cast<Ticks>(std::llround(offset))};
    }

    std::string drawClip(const Clip& clip, std::int64_t frame) {
        SourcePlayer& player = players_.at(clip.source);
        const Time target = sourceTimeAt(clip, player, frame);
        if (player.activeClip != &clip || target < player.lastTarget) {
            if (!player.video->seekTo(target)) return player.video->reader().error();
            player.activeClip = &clip;
        }
        player.lastTarget = target;
        AVFrame* decoded = player.video->frameAtTime(target);
        if (!decoded) {
            const std::string& why = player.video->reader().error();
            return why.empty() ? pathToUtf8(player.source->file) + ": no picture at " + std::to_string(target.seconds()) + " s"
                               : why;
        }
        if (!player.uploaded || player.video->sourceTime() != player.uploadedTime) {
            const media::ColorInterpretation color{player.info.video->matrix, player.info.video->range};
            if (std::string error = player.converter.convert(decoded, color, media::ScaleFilter::PixelSharp, player.pixels,
                                                             0, 0, player.pixels.width, player.pixels.height);
                !error.empty()) {
                return error;
            }
            compositor_.updateImage(player.gpu, player.pixels);
            player.uploadedTime = player.video->sourceTime();
            player.uploaded = true;
        }

        const FramingResult framing = computeFraming(player.gpu.width, player.gpu.height, player.source->hudCrop,
                                                     clip.framingFor(options_.preset.aspect), width_, height_);
        const auto rect = [](const Box& b) {
            return RectF{static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.width),
                         static_cast<float>(b.height)};
        };
        RectF source = rect(framing.source);
        const TransitionLook look = transitionLook(clip, frame);
        // Slide and zoom by moving the sampled area; the picture's own edge
        // pixels fill whatever would otherwise be empty.
        const float cx = source.x + source.width / 2, cy = source.y + source.height / 2;
        source.width /= look.zoom;
        source.height /= look.zoom;
        source.x = cx - source.width / 2 + look.slideX * source.width;
        source.y = cy - source.height / 2 + look.slideY * source.height;
        ImageEffect effect;
        effect.motionX = look.blurX * source.width;
        effect.motionY = look.blurY * source.height;
        effect.glitch = look.glitch;
        effect.glitchSeed = static_cast<float>(frame % 97);

        if (framing.background) {
            compositor_.drawBlurredBackground(player.gpu, rect(framing.backgroundSource), 0.35f * look.brightness);
        }
        compositor_.drawImage(player.gpu, source, rect(framing.target),
                              player.source->pixelArt ? ImageFilter::PixelSharp : ImageFilter::Smooth, 1.0f,
                              look.brightness, effect);
        if (look.flash > 0.0f) {
            compositor_.drawFill({0, 0, static_cast<float>(width_), static_cast<float>(height_)}, {1, 1, 1, look.flash});
        }
        return {};
    }

    /// What a transition does to the picture on one frame.
    struct TransitionLook {
        float slideX = 0, slideY = 0;  ///< In picture widths and heights.
        float blurX = 0, blurY = 0;    ///< Streak length, same units.
        float zoom = 1.0f;
        float flash = 0;               ///< White over the picture, 0 to 1.
        float glitch = 0;
        float brightness = 1.0f;
    };

    /// Where `frame` is within a transition: 0 at its start, 0.5 at the cut,
    /// 1 at its end; negative when no transition touches this frame.
    static float transitionProgress(const Transition& transition, std::int64_t cutFrame, std::int64_t frame, float shift = 0.0f) {
        if (transition.type == TransitionType::Cut || transition.frames <= 0) return -1.0f;
        const std::int64_t before = transition.frames / 2, after = transition.frames - before;
        const std::int64_t offset = frame - cutFrame;  // negative on the outgoing clip
        if (offset < -before || offset >= after) return -1.0f;
        const float position = static_cast<float>(offset) + 0.5f + shift;
        return position < 0 ? 0.5f + 0.5f * position / static_cast<float>(std::max<std::int64_t>(before, 1))
                            : 0.5f + 0.5f * position / static_cast<float>(after);
    }

    TransitionLook transitionLook(const Clip& clip, std::int64_t frame) const {
        // The transition into this clip, or the one into the next clip.
        const Transition* transition = nullptr;
        std::int64_t cutFrame = 0;
        if (transitionProgress(clip.transition, clip.timelineFrame, frame) >= 0.0f && clip.timelineFrame > 0) {
            transition = &clip.transition;
            cutFrame = clip.timelineFrame;
        } else if (const Clip* next = cut_->clipAt(clip.endFrame()); next && transitionProgress(next->transition, next->timelineFrame, frame) >= 0.0f) {
            transition = &next->transition;
            cutFrame = next->timelineFrame;
        }
        TransitionLook look;
        if (!transition) return look;
        const float p = std::clamp(transitionProgress(*transition, cutFrame, frame), 0.0f, 1.0f);
        const bool outgoing = frame < cutFrame;
        // 0 far from the cut, 1 at the cut, on either side.
        const float nearCut = outgoing ? p * 2.0f : (1.0f - p) * 2.0f;
        const float eased = nearCut * nearCut;  // slow far from the cut, fast at it
        switch (transition->type) {
            case TransitionType::WhipLeft:
            case TransitionType::WhipRight:
            case TransitionType::WhipUp:
            case TransitionType::WhipDown: {
                const bool horizontal = transition->type == TransitionType::WhipLeft || transition->type == TransitionType::WhipRight;
                const float direction = (transition->type == TransitionType::WhipLeft || transition->type == TransitionType::WhipUp) ? 1.0f : -1.0f;
                // The camera swings one way throughout: the old picture leaves
                // in that direction and the new one arrives from the other side.
                const float slide = direction * 0.9f * eased * (outgoing ? 1.0f : -1.0f);
                const float blur = 0.9f * nearCut;  // speed is highest at the cut
                (horizontal ? look.slideX : look.slideY) = slide;
                (horizontal ? look.blurX : look.blurY) = blur;
                break;
            }
            case TransitionType::ZoomPunch:
                // Push in on the way out, land from closer on the way in.
                look.zoom = outgoing ? 1.0f + 0.18f * eased : 1.0f + 0.35f * eased;
                break;
            case TransitionType::Flash: look.flash = outgoing ? eased * 0.85f : nearCut * nearCut * nearCut; break;
            case TransitionType::Glitch: look.glitch = nearCut; break;
            case TransitionType::DipToBlack: look.brightness = 1.0f - nearCut; break;
            case TransitionType::Cut: break;
        }
        return look;
    }

    struct Style {
        graphics::TextStyle text;
        RgbaF fill, outline, shadow;
    };

    Style styleFor(const std::string& name, double scale) const {
        Style style;
        const bool title = name == "title";
        const float size = (title ? 150.0f : name == "small" ? 34.0f : 64.0f) * unit_ * static_cast<float>(scale);
        style.text.font = title ? brand_.displayFont : brand_.bodyFont;
        style.text.size = std::max(size, 4.0f);
        style.text.tracking = title ? 10.0f : 40.0f;
        style.text.lineSpacing = 1.0f;
        style.text.outline = title ? size * 0.035f : 0.0f;
        style.text.shadowBlur = size * 0.10f;
        style.text.shadowOffsetY = size * 0.04f;
        style.text.align = graphics::TextAlign::Centre;
        style.fill = toRgba(brand_.text);
        style.outline = toRgba(brand_.shadow);
        style.shadow = toRgba(brand_.shadow, 0.85f);
        return style;
    }

    const TextEntry* text(const std::string& content, const Style& style) {
        TextKey key{content, pathToUtf8(style.text.font), static_cast<int>(std::lround(style.text.size * 1000.0f)),
                    style.text.outline > 0.0f};
        const auto found = texts_.find(key);
        if (found != texts_.end()) return found->second.gpu.valid() ? &found->second : nullptr;
        TextEntry& entry = texts_[key];
        std::string error;
        graphics::TextBitmap bitmap = rasterizer_.rasterize(content, style.text, error);
        if (bitmap.empty()) {
            report_.warnings.push_back("Text \"" + content + "\" not drawn: " + error);
            return nullptr;
        }
        if (bitmap.missingGlyphs > 0) {
            report_.warnings.push_back("Text \"" + content + "\": the font lacks " + std::to_string(bitmap.missingGlyphs) +
                                       " of its characters");
        }
        entry.gpu = compositor_.createText(bitmap);
        bitmap.fill = {};
        bitmap.outline = {};
        bitmap.shadow = {};
        entry.metrics = std::move(bitmap);
        return &entry;
    }

    /// The area text and logos stay inside. Vertical formats lose more at the
    /// top and bottom to the apps' own interface.
    Box safeArea() const {
        const bool vertical = height_ > width_;
        const double marginX = width_ * 0.07, marginTop = height_ * (vertical ? 0.12 : 0.07),
                     marginBottom = height_ * (vertical ? 0.20 : 0.07);
        return {marginX, marginTop, width_ - marginX * 2, height_ - marginTop - marginBottom};
    }

    /// Top-left corner for a block of the given size pinned to `anchor`.
    void place(Anchor anchor, double blockWidth, double blockHeight, float& x, float& y) const {
        const Box safe = safeArea();
        const int column = static_cast<int>(anchor) % 3, row = static_cast<int>(anchor) / 3;
        const double px = column == 0 ? safe.x : column == 1 ? safe.x + (safe.width - blockWidth) / 2 : safe.x + safe.width - blockWidth;
        const double py = row == 0 ? safe.y : row == 1 ? safe.y + (safe.height - blockHeight) / 2 : safe.y + safe.height - blockHeight;
        x = static_cast<float>(px);
        y = static_cast<float>(py);
    }

    void drawTextBlock(const std::string& content, Style style, float centreX, float top, float opacity, bool fitWidth) {
        // Shrink a line that would not fit between the safe margins.
        if (fitWidth) {
            std::string error;
            float widest = 0;
            for (std::size_t start = 0; start <= content.size();) {
                const std::size_t end = std::min(content.find('\n', start), content.size());
                widest = std::max(widest, rasterizer_.measure(std::string_view(content).substr(start, end - start), style.text, error));
                start = end + 1;
            }
            const auto limit = static_cast<float>(safeArea().width);
            if (widest > limit && widest > 0) {
                const float factor = limit / widest;
                style.text.size *= factor;
                style.text.outline *= factor;
                style.text.shadowBlur *= factor;
                style.text.shadowOffsetY *= factor;
            }
        }
        const TextEntry* entry = text(content, style);
        if (!entry) return;
        const float x = std::round(centreX - entry->metrics.blockWidth / 2.0f) + static_cast<float>(entry->metrics.offsetX);
        const float y = std::round(top) + static_cast<float>(entry->metrics.offsetY);
        compositor_.drawText(entry->gpu, x, y, style.fill, style.outline, style.shadow, opacity);
        lastBlockHeight_ = entry->metrics.blockHeight;
    }

    float fadeFor(std::int64_t frame, std::int64_t start, std::int64_t end) const {
        // 0.15 s in and out, so overlays never pop.
        const float fadeFrames = std::max(1.0f, static_cast<float>(project_.frameRate.perSecond()) * 0.15f);
        const float in = static_cast<float>(frame - start + 1) / fadeFrames;
        const float out = static_cast<float>(end - frame) / fadeFrames;
        return ease(std::min(in, out));
    }

    void drawLogo(const GpuImage& logo, double heightUnits, Anchor anchor, float opacity) {
        const double h = heightUnits * unit_;
        const double w = h * logo.width / logo.height;
        float x = 0, y = 0;
        place(anchor, w, h, x, y);
        compositor_.drawImage(logo, {0, 0, static_cast<float>(logo.width), static_cast<float>(logo.height)},
                              {std::round(x), std::round(y), static_cast<float>(w), static_cast<float>(h)},
                              ImageFilter::Smooth, opacity);
    }

    void drawOverlay(const Overlay& overlay, std::int64_t frame) {
        const float opacity = fadeFor(frame, overlay.timelineFrame, overlay.endFrame());
        if (overlay.kind != OverlayKind::Text) {
            const bool studio = overlay.kind == OverlayKind::StudioLogo;
            const GpuImage& logo = studio ? studioLogo_ : gameLogo_;
            if (logo.valid()) {
                drawLogo(logo, 160.0 * overlay.scale, overlay.anchor, opacity);
                return;
            }
            // No logo file yet: fall back to the name in the brand's type.
            Overlay fallback = overlay;
            fallback.kind = OverlayKind::Text;
            fallback.text = studio ? brand_.studioName : brand_.gameTitle;
            fallback.style = studio ? "small" : "callout";
            drawOverlay(fallback, frame);
            return;
        }
        Style style = styleFor(overlay.style, overlay.scale);
        std::string error;
        // Measure first so the anchor works on the block's real size.
        const graphics::TextBitmap* metrics = nullptr;
        if (const TextEntry* entry = text(overlay.text, style)) metrics = &entry->metrics;
        if (!metrics) return;
        if (metrics->blockWidth > static_cast<float>(safeArea().width)) {
            const float factor = static_cast<float>(safeArea().width) / metrics->blockWidth;
            style = styleFor(overlay.style, overlay.scale * factor);
            if (const TextEntry* entry = text(overlay.text, style)) metrics = &entry->metrics; else return;
        }
        float x = 0, y = 0;
        place(overlay.anchor, metrics->blockWidth, metrics->blockHeight, x, y);
        drawTextBlock(overlay.text, style, x + metrics->blockWidth / 2.0f, y, opacity, false);
    }

    void drawEndCard(std::int64_t cardFrame) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float appear = ease(static_cast<float>(cardFrame + 1) / (fps * 0.35f));
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        // The brand colour rising from the bottom edge: one strip per pixel
        // row pair, edges on whole pixels so strips neither gap nor overlap.
        const int glowTop = static_cast<int>(h * 0.55f);
        for (int row = glowTop; row < height_; row += 2) {
            const float t = static_cast<float>(row - glowTop) / static_cast<float>(height_ - glowTop);
            compositor_.drawFill({0, static_cast<float>(row), w, static_cast<float>(std::min(2, height_ - row))},
                                 toRgba(brand_.primary, 0.32f * t * t * appear));
        }

        const float centreX = w / 2.0f;
        float y = h * 0.30f;
        if (gameLogo_.valid()) {
            const float maxWidth = static_cast<float>(safeArea().width);
            float logoHeight = 330.0f * unit_;
            float logoWidth = logoHeight * static_cast<float>(gameLogo_.width) / static_cast<float>(gameLogo_.height);
            if (logoWidth > maxWidth) {
                logoHeight *= maxWidth / logoWidth;
                logoWidth = maxWidth;
            }
            compositor_.drawImage(gameLogo_, {0, 0, static_cast<float>(gameLogo_.width), static_cast<float>(gameLogo_.height)},
                                  {std::round(centreX - logoWidth / 2), std::round(y), logoWidth, logoHeight},
                                  ImageFilter::Smooth, appear);
            y += logoHeight;
        } else {
            drawTextBlock(brand_.gameTitle, styleFor("title", 1.0), centreX, y, appear, true);
            y += lastBlockHeight_;
        }
        y += 40.0f * unit_;

        const int ctaIndex = cut_->endCard.callToAction >= 0 &&
                                     cut_->endCard.callToAction < static_cast<int>(brand_.callsToAction.size())
                                 ? cut_->endCard.callToAction
                                 : static_cast<int>(brand_.defaultCallToAction);
        if (!brand_.callsToAction.empty()) {
            Style cta = styleFor("callout", 1.15);
            cta.fill = toRgba(brand_.secondary);
            // The call to action arrives a moment after the title.
            const float ctaAppear = ease((static_cast<float>(cardFrame) - fps * 0.25f) / (fps * 0.35f));
            drawTextBlock(brand_.callsToAction[static_cast<std::size_t>(ctaIndex)], cta, centreX, y, ctaAppear, true);
        }

        const Box safe = safeArea();
        const float bottom = static_cast<float>(safe.y + safe.height);
        Style small = styleFor("small", 1.0);
        small.fill.a *= 0.8f;
        if (studioLogo_.valid()) {
            const float logoHeight = 90.0f * unit_;
            const float logoWidth = logoHeight * static_cast<float>(studioLogo_.width) / static_cast<float>(studioLogo_.height);
            compositor_.drawImage(studioLogo_, {0, 0, static_cast<float>(studioLogo_.width), static_cast<float>(studioLogo_.height)},
                                  {std::round(centreX - logoWidth / 2), std::round(bottom - logoHeight), logoWidth, logoHeight},
                                  ImageFilter::Smooth, appear);
        } else if (!brand_.studioName.empty()) {
            drawTextBlock(brand_.studioName, small, centreX, bottom - 44.0f * unit_, appear, true);
        }
        if (!brand_.legalLine.empty()) {
            Style legal = styleFor("small", 0.6);
            legal.fill.a *= 0.6f;
            drawTextBlock(brand_.legalLine, legal, centreX, bottom + 8.0f * unit_, appear, true);
        }
    }

    const Project& project_;
    const BrandConfig& brand_;
    const RenderOptions& options_;
    RenderReport& report_;
    const Cut* cut_ = nullptr;
    Compositor compositor_;
    graphics::TextRasterizer rasterizer_;
    std::map<std::string, SourcePlayer> players_;
    std::map<TextKey, TextEntry> texts_;
    std::unique_ptr<media::AudioReader> music_;
    GpuImage studioLogo_, gameLogo_;
    std::vector<float> scratch_;
    int width_ = 0, height_ = 0;
    float unit_ = 1.0f;
    float lastBlockHeight_ = 0;
    std::int64_t nextAudioFrame_ = -1;
    std::vector<float> musicMix_, effectsMix_;
    std::map<std::size_t, audio::SfxSound> effectSounds_;
    float duckLevel_ = 0.0f;
};

}  // namespace

struct CutRenderer::Impl {
    Project project;
    BrandConfig brand;
    RenderOptions options;
    RenderReport report;
    Renderer renderer;
    Impl(const Project& p, const BrandConfig& b, const RenderOptions& o)
        : project(p), brand(b), options(o), renderer(project, brand, options, report) {}
};

CutRenderer::CutRenderer(const Project& project, const BrandConfig& brand, const RenderOptions& options)
    : impl_(std::make_unique<Impl>(project, brand, options)) {}
CutRenderer::~CutRenderer() = default;
std::string CutRenderer::prepare() { return impl_->renderer.prepare(); }
std::int64_t CutRenderer::totalFrames() const { return impl_->renderer.totalFrames(); }
std::string CutRenderer::drawFrame(std::int64_t frame, media::Image& out) { return impl_->renderer.drawFrame(frame, out); }
std::string CutRenderer::drawFrameLive(std::int64_t frame, bgfx::TextureHandle& texture, bool& flipped) {
    return impl_->renderer.drawFrameLive(frame, texture, flipped);
}
std::string CutRenderer::mixAudio(std::int64_t frame, std::vector<float>& out) { return impl_->renderer.mixAudio(frame, out); }
const RenderReport& CutRenderer::report() const { return impl_->report; }

std::string renderCut(const Project& project, const BrandConfig& brand, const std::filesystem::path& output,
                      const RenderOptions& options, RenderReport& report) {
    report = {};
    CutRenderer renderer(project, brand, options);
    // Whatever happens, hand back the warnings gathered so far.
    struct CopyWarnings {
        CutRenderer& from;
        RenderReport& to;
        ~CopyWarnings() { to.warnings = from.report().warnings; }
    } copyWarnings{renderer, report};
    if (std::string error = renderer.prepare(); !error.empty()) return error;

    const std::int64_t total = renderer.totalFrames();
    const std::int64_t first = std::clamp<std::int64_t>(options.firstFrame, 0, total);
    const std::int64_t last = options.frameCount > 0 ? std::min(first + options.frameCount, total) : total;
    if (last <= first) return "there are no frames to render in that range";

    media::MovieSettings settings;
    settings.format = options.format;
    settings.speed = options.speed;
    settings.quality = options.quality;
    settings.encoderName = options.encoderName;
    settings.width = options.preset.width;
    settings.height = options.preset.height;
    settings.frameRate = project.frameRate;
    std::string error;
    std::unique_ptr<media::MovieWriter> writer = media::MovieWriter::create(output, settings, error);
    if (!writer) return error;
    report.videoEncoder = writer->videoEncoderName();

    // Sound first: mix the whole range, then master it as one piece, because
    // loudness is a property of the whole programme, not of a moment.
    std::vector<float> mixed, audio;
    std::vector<std::size_t> offsets;
    for (std::int64_t frame = first; frame < last; ++frame) {
        if (error = renderer.mixAudio(frame, audio); !error.empty()) return error;
        offsets.push_back(mixed.size());
        mixed.insert(mixed.end(), audio.begin(), audio.end());
    }
    offsets.push_back(mixed.size());
    const audio::LoudnessReport loudness = audio::master(mixed);
    report.loudnessMeasured = loudness.measured;
    report.loudnessLufs = loudness.outputLufs;
    report.truePeakDb = loudness.truePeakDb;
    if (!loudness.measured) {
        // Silent, or nearly: nothing to normalise, but still keep it legal.
        for (float& sample : mixed) sample = std::clamp(sample, -1.0f, 1.0f);
    }

    media::Image picture;
    for (std::int64_t frame = first; frame < last; ++frame) {
        if (error = renderer.drawFrame(frame, picture); !error.empty()) return error;
        if (!writer->writeVideo(picture)) return writer->error();
        const auto index = static_cast<std::size_t>(frame - first);
        if (!writer->writeAudio(std::span<const float>(mixed).subspan(offsets[index], offsets[index + 1] - offsets[index]))) {
            return writer->error();
        }
        if (options.progress && ((frame - first) % 10 == 0 || frame + 1 == last)) {
            if (!options.progress(static_cast<double>(frame + 1 - first) / static_cast<double>(last - first))) return "cancelled";
        }
    }
    if (!writer->finish()) return writer->error();
    report.framesWritten = writer->videoFramesWritten();
    report.audioFramesWritten = writer->audioFramesWritten();
    return {};
}

std::string renderStill(const Project& project, const BrandConfig& brand, const RenderOptions& options,
                        std::int64_t frame, media::Image& out, RenderReport& report) {
    report = {};
    CutRenderer renderer(project, brand, options);
    std::string error = renderer.prepare();
    if (error.empty() && (frame < 0 || frame >= renderer.totalFrames())) {
        error = "frame " + std::to_string(frame) + " is outside the cut (0 to " + std::to_string(renderer.totalFrames() - 1) + ")";
    }
    if (error.empty()) error = renderer.drawFrame(frame, out);
    report.warnings = renderer.report().warnings;
    return error;
}

}  // namespace tbr
