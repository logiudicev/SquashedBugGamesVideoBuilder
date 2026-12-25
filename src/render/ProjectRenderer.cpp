#include "render/ProjectRenderer.hpp"

#include "media/AlphaMovie.hpp"
#include "media/CoverUp.hpp"

#include "audio/Mastering.hpp"
#include "audio/SfxSynth.hpp"
#include "core/CameraMoves.hpp"
#include "core/Captions.hpp"
#include "core/CubeLut.hpp"
#include "core/FramingMath.hpp"
#include "core/PathText.hpp"
#include "core/SpeedRamp.hpp"
#include "core/SpotlightText.hpp"
#include "core/TextMotion.hpp"
#include "graphics/TextRaster.hpp"
#include "media/AudioReader.hpp"
#include "media/ImageFile.hpp"
#include "media/QrCode.hpp"
#include "media/VideoReader.hpp"
#include "render/Compositor.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <set>
#include <tuple>

namespace tbr {
namespace {

using media::kAudioChannels;
using media::kAudioRate;

RgbaF toRgba(Color c, float alpha = 1.0f) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f * alpha};
}

float decibelsToGain(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }

/// Songs come at every level: a modern master ten units louder than an
/// unmastered mix. Effects and game sound have levels of their own, so the
/// song is first brought to one level, and the same edit has the same
/// balance whichever song is chosen. Returns the gain for `file` in dB,
/// measured once (the whole song, up to ten minutes) and remembered.
double songTrimDb(const std::filesystem::path& file) {
    static std::mutex mutex;
    static std::map<std::string, double> known;
    static bool loaded = false;
    // Remembered between runs, so a song is listened to once, not at every start.
    std::error_code ec;
    static const std::filesystem::path remembered = std::filesystem::temp_directory_path(ec) / "tbr_trailer_studio_song_levels_v2.txt";
    const auto size = std::filesystem::file_size(file, ec);
    const auto time = ec ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(file, ec);
    // (A file time is 128 bits wide on macOS.)
    const std::string key = pathToUtf8(file) + "|" + std::to_string(static_cast<unsigned long long>(ec ? 0 : size)) + "|" +
                            std::to_string(static_cast<long long>(time.time_since_epoch().count()));
    {
        const std::lock_guard lock(mutex);
        if (!loaded) {
            loaded = true;
            // (A list grown very long is started afresh.)
            if (std::filesystem::file_size(remembered, ec) > 512 * 1024 && !ec) std::filesystem::remove(remembered, ec);
            std::ifstream in(remembered, std::ios::binary);
            for (std::string line; std::getline(in, line);) {
                const std::size_t tab = line.rfind('\t');
                if (tab == std::string::npos) continue;
                try {
                    const double value = std::stod(line.substr(tab + 1));
                    if (value >= -12.0 && value <= 12.0) known[line.substr(0, tab)] = value;
                } catch (...) {
                    // A damaged line is a song to listen to again.
                }
            }
        }
        if (const auto found = known.find(key); found != known.end()) return found->second;
    }
    double trim = 0.0;
    bool measured = false;
    if (const media::ProbeResult probed = media::probe(file); probed.ok()) {
        std::string error;
        if (auto reader = media::AudioReader::open(*probed.info, error)) {
            // The whole song (its first ten minutes), read through from the
            // start: where a song's length is only a guess (raw AAC, some
            // MP3s) nothing else is sure to hear all of it. Fed to the meter
            // a second at a time, so a long song takes no memory.
            audio::LoudnessMeter meter;
            std::vector<float> chunk(static_cast<std::size_t>(48000) * 2);
            for (std::int64_t heard = 0; heard < static_cast<std::int64_t>(48000) * 600;) {
                const std::size_t got = reader->read(chunk.data(), 48000);
                meter.add(std::span<const float>(chunk.data(), got * 2));
                heard += static_cast<std::int64_t>(got);
                if (got < 48000) break;
            }
            double lufs = 0;
            constexpr double kSongLufs = -16.0;
            if (meter.loudness(lufs)) trim = std::clamp(kSongLufs - lufs, -12.0, 12.0), measured = true;
        }
    }
    const std::lock_guard lock(mutex);
    known[key] = trim;
    if (measured && key.find_first_of("\t\r\n") == std::string::npos) {
        std::ofstream out(remembered, std::ios::binary | std::ios::app);
        out << key << '\t' << trim << '\n';
    }
    return trim;
}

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
    bool missing = false;  ///< Could not be opened; shown as a placeholder.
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
        for (auto& [file, picture] : pictures_) compositor_.destroy(picture);
        for (auto& [file, picture] : softPictures_) compositor_.destroy(picture);
        for (auto& [url, code] : qrImages_) compositor_.destroy(code);
        compositor_.destroy(studioLogo_);
        compositor_.destroy(gameLogo_);
        compositor_.destroy(endCardBackground_);
        compositor_.destroy(studioCardBackground_);
        compositor_.shutdown();
    }

    std::string prepare() {
        cut_ = options_.cutId.empty() ? (project_.cuts.empty() ? nullptr : &project_.cuts.front())
                                      : project_.findCut(options_.cutId);
        if (!cut_) {
            return options_.cutId.empty() ? "the project has no cuts" : "the project has no cut named \"" + options_.cutId + "\"";
        }
        timing_ = project_.timingOf(*cut_);
        if (const std::string problem = validateProject(project_); !problem.empty()) return problem;
        if (cut_->totalFrames() <= 0) return "the cut \"" + cut_->id + "\" is empty";
        if (!options_.soundOnly) {
            if (std::string error = compositor_.init(); !error.empty()) return error;
        }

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
            if (!probed.ok() && options_.missingFootageAsPlaceholder) {
                if (options_.soundOnly) {
                    SourcePlayer& silent = players_[clip.source];
                    silent.source = source;
                    silent.missing = true;
                } else {
                    addPlaceholder(clip.source, *source);
                }
                continue;
            }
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
            if (options_.soundOnly) {
                if (player.info.audio) {
                    player.audio = media::AudioReader::open(player.info, error);
                    if (!player.audio) return error;
                }
                continue;
            }
            std::unique_ptr<media::VideoReader> reader = media::VideoReader::open(player.info, error);
            if (!reader) return error;
            player.video = std::make_unique<media::ConformedVideo>(std::move(reader), project_.frameRate);
            int w = player.info.video->width, h = player.info.video->height;
            if (options_.sourceHeightLimit > 0 && h > options_.sourceHeightLimit) {
                const double shrink = static_cast<double>(options_.sourceHeightLimit) / h;
                w = std::max(2, static_cast<int>(std::lround(w * shrink / 2.0)) * 2);
                h = std::max(2, options_.sourceHeightLimit / 2 * 2);
            }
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
            // Measured now, not while playing.
            (void)songTrimDb(project_.music);
            for (const auto& song : project_.moreMusic) (void)songTrimDb(song);
        }
        if (options_.soundOnly) return {};
        if (!brand_.defaultLut.empty()) {
            const CubeLutResult lut = loadCubeLut(brand_.defaultLut);
            if (lut.ok()) {
                compositor_.setGrade(*lut.lut, static_cast<float>(brand_.gradeStrength));
            } else {
                report_.warnings.push_back("Color grade not applied: " + lut.error);
            }
        }
        studioLogo_ = loadLogo(brand_.studioLogo, "Studio logo", studioLogoTransparent_);
        gameLogo_ = loadLogo(brand_.gameLogo, "Game logo", gameLogoTransparent_);
        bool unused = false;
        endCardBackground_ = loadLogo(brand_.endCardBackground, "End card background", unused);
        studioCardBackground_ = loadLogo(brand_.studioCardBackground, "Studio card background", unused);
        return {};
    }

    /// A capture that could not be opened, in the preview: dark diagonal
    /// stripes in place of its picture, and no sound.
    void addPlaceholder(const std::string& id, const ProjectSource& source) {
        SourcePlayer& player = players_[id];
        player.source = &source;
        player.missing = true;
        media::VideoStreamInfo video;
        video.width = 1920;
        video.height = 1080;
        player.info.video = video;
        const int w = 480, h = 270;
        player.pixels = media::Image(w, h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const bool stripe = ((x + y) / 24) % 2 == 0;
                std::uint8_t* pixel = player.pixels.at(x, y);
                pixel[0] = stripe ? 70 : 28;
                pixel[1] = stripe ? 22 : 18;
                pixel[2] = stripe ? 26 : 20;
                pixel[3] = 255;
            }
        }
        player.gpu = compositor_.createImage(w, h);
        compositor_.updateImage(player.gpu, player.pixels);
        player.uploaded = true;
        report_.warnings.push_back("Missing footage, shown as stripes: " + pathToUtf8(source.file));
    }

    std::int64_t totalFrames() const { return cut_->totalFrames(); }

    /// What prepare() opened, by the things that would make it open something else.
    struct Opened {
        struct Source {
            std::filesystem::path file;
            ColorOverride matrix{};
            RangeOverride range{};
            bool missing = false;
            bool operator==(const Source&) const = default;
        };
        std::map<std::string, Source> sources;
        std::filesystem::path music, lut, studioLogo, gameLogo, endCardBackground, studioCardBackground;
    };

    [[nodiscard]] Opened opened() const {
        Opened result;
        for (const auto& [id, player] : players_) {
            if (player.source) result.sources[id] = {player.source->file, player.source->colorMatrix, player.source->colorRange, player.missing};
        }
        result.music = project_.music;
        result.lut = brand_.defaultLut;
        result.studioLogo = brand_.studioLogo;
        result.gameLogo = brand_.gameLogo;
        result.endCardBackground = brand_.endCardBackground;
        result.studioCardBackground = brand_.studioCardBackground;
        return result;
    }

    /// Whether a renderer that opened `was` can show `project` with `brand`
    /// without opening any capture, music or color grade again.
    [[nodiscard]] bool fits(const Opened& was, const Project& project, const BrandConfig& brand) const {
        const Cut* cut = options_.cutId.empty() ? (project.cuts.empty() ? nullptr : &project.cuts.front()) : project.findCut(options_.cutId);
        if (!cut || cut->totalFrames() <= 0 || !validateProject(project).empty()) return false;
        if (project.music != was.music || brand.defaultLut != was.lut || project.frameRate != project_.frameRate) return false;
        for (const Clip& clip : cut->clips) {
            const ProjectSource* source = project.findSource(clip.source);
            const auto found = was.sources.find(clip.source);
            if (!source || found == was.sources.end()) return false;
            if (found->second != Opened::Source{source->file, source->colorMatrix, source->colorRange, found->second.missing}) return false;
            // A missing capture that is back where it was is opened again.
            std::error_code ec;
            if (found->second.missing && std::filesystem::exists(source->file, ec)) return false;
        }
        return true;
    }

    /// The project and the brand this renderer looks at were just replaced by
    /// ones that fit(): point at the new ones and forget what was worked out
    /// from the old. The open captures, the music and the text stay.
    void rebind(const Opened& was) {
        cut_ = options_.cutId.empty() ? &project_.cuts.front() : project_.findCut(options_.cutId);
        timing_ = project_.timingOf(*cut_);
        for (auto& [id, player] : players_) {
            player.source = project_.findSource(id);
            player.activeClip = player.audioClip = nullptr;
            // Trims and covers are applied when a picture is uploaded.
            player.uploaded = false;
        }
        if (backdrop_ && !backdrop_->source) backdrop_ = nullptr;
        nextAudioFrame_ = -1;
        extraSounds_.clear();
        effectSounds_.clear();
        recordedListed_ = false;
        recordedFiles_.clear();
        report_.warnings.clear();
        if (options_.soundOnly) return;  // no pictures to swap
        compositor_.setGradeStrength(static_cast<float>(brand_.gradeStrength));
        const auto reload = [&](GpuImage& image, const std::filesystem::path& before, const std::filesystem::path& now, const char* what,
                                bool& transparent) {
            if (before == now) return;
            forgetImage(image);
            image = loadLogo(now, what, transparent);
        };
        bool unused = false;
        reload(studioLogo_, was.studioLogo, brand_.studioLogo, "Studio logo", studioLogoTransparent_);
        reload(gameLogo_, was.gameLogo, brand_.gameLogo, "Game logo", gameLogoTransparent_);
        reload(endCardBackground_, was.endCardBackground, brand_.endCardBackground, "End card background", unused);
        reload(studioCardBackground_, was.studioCardBackground, brand_.studioCardBackground, "Studio card background", unused);
    }

    /// Draws timeline frame `frame` and reads it back.
    std::string drawFrame(std::int64_t frame, media::Image& out) {
        if (std::string error = compose(frame); !error.empty()) return error;
        return compositor_.end(out, true, static_cast<std::uint32_t>(frame));
    }

    const std::vector<CutRenderer::ShownText>& shownTexts() const { return shownTexts_; }

    std::string drawFrameLive(std::int64_t frame, bgfx::TextureHandle& texture, bool& flipped) {
        if (std::string error = compose(frame); !error.empty()) return error;
        texture = compositor_.endLive(flipped, static_cast<std::uint32_t>(frame));
        return {};
    }

    std::string compose(std::int64_t frame) {
        compositor_.begin(width_, height_);
        shownTexts_.clear();
        const std::int64_t body = cut_->bodyFrames();
        if (frame < body) {
            // A freeze-frame reveal holds the picture from the moment it starts, in gray.
            const Overlay* freeze = nullptr;
            if (project_.spotlight.reveal == RevealStyle::Freeze) {
                for (const Overlay& overlay : cut_->overlays) {
                    if (overlay.kind == OverlayKind::CharacterCard && frame >= overlay.timelineFrame && frame < overlay.endFrame()) freeze = &overlay;
                }
            }
            if (freeze) {
                if (const Clip* clip = cut_->clipAt(freeze->timelineFrame)) {
                    const float fps = static_cast<float>(project_.frameRate.perSecond());
                    const float gray = std::min(1.0f, static_cast<float>(frame - freeze->timelineFrame + 1) / (fps * 0.12f)) *
                                       ease(static_cast<float>(freeze->endFrame() - frame) / std::max(1.0f, fps * 0.2f));
                    if (std::string error = drawClip(*clip, freeze->timelineFrame, 0.9f * gray, 1.0f - 0.25f * gray); !error.empty()) return error;
                }
            } else if (const Clip* clip = cut_->clipAt(frame)) {
                // Under a card that covers the whole frame the shot is not seen:
                // its picture is only kept up to date. The frame has one blur,
                // and the card needs it for its own background.
                const bool covered = std::any_of(cut_->overlays.begin(), cut_->overlays.end(), [&](const Overlay& overlay) {
                    return (overlay.kind == OverlayKind::StudioCard || overlay.kind == OverlayKind::Notice) && frame >= overlay.timelineFrame &&
                           frame < overlay.endFrame();
                });
                if (std::string error = covered ? uploadClipFrame(*clip, frame) : drawClip(*clip, frame); !error.empty()) return error;
            }
            for (const Overlay& overlay : cut_->overlays) {
                // Each output shape may give a text or picture its own place and size.
                if (frame >= overlay.timelineFrame && frame < overlay.endFrame()) drawOverlay(overlay.placedFor(options_.preset.aspect), frame);
            }
            drawMusicCredit(frame);
        } else if (cut_->endCard.enabled) {
            if (!cut_->clips.empty()) {
                // Make sure the backdrop is the edit's final picture.
                const Clip& lastClip = cut_->clips.back();
                if (std::string error = uploadClipFrame(lastClip, lastClip.endFrame() - 1); !error.empty()) return error;
            }
            drawEndCard(frame - body);
        }
        return {};
    }

    /// The file of song `track` of the joined music.
    const std::filesystem::path& songFile(std::size_t track) const {
        return track == 0 || track > project_.moreMusic.size() ? project_.music : project_.moreMusic[track - 1];
    }

    /// Reads `count` samples of the joined music for the timeline from audio
    /// sample `begin` into scratch_, each piece as it is due. Where two join,
    /// the incoming song fades in (equal power) over what leads up to its
    /// downbeat, so the downbeat lands at full level on the bar line, and the
    /// outgoing song fades out after it.
    std::string readJoinedMusic(std::int64_t begin, std::size_t count) {
        const std::vector<MusicPiece>& plan = timing_.musicPlan;
        if (plan != planSeen_) {
            planSeen_ = plan;
            pieces_.clear();
            pieces_.resize(plan.size());
        }
        std::fill(scratch_.begin(), scratch_.begin() + static_cast<std::ptrdiff_t>(count * kAudioChannels), 0.0f);
        const std::int64_t from = kAudioRate.indexAt(timing_.musicIn) + begin;
        const std::int64_t to = from + static_cast<std::int64_t>(count);
        const std::int64_t fade = std::max<std::int64_t>(1, kAudioRate.indexAt(Time::fromSecondsRounded(project_.musicCrossfadeSeconds)));
        for (std::size_t k = 0; k < plan.size(); ++k) {
            const std::int64_t start = kAudioRate.indexAt(plan[k].at);
            const std::int64_t join = kAudioRate.indexAt(plan[k].end());
            // The lead-in: as much of the fade as the song has before the piece starts.
            const std::int64_t leadIn = k > 0 ? std::min(fade, kAudioRate.indexAt(plan[k].sourceIn)) : 0;
            const bool hasNext = k + 1 < plan.size();
            const std::int64_t stop = hasNext ? join + fade : std::numeric_limits<std::int64_t>::max();
            PieceReader& piece = pieces_[k];
            if (stop <= from) {
                piece.reader.reset();  // played: let the file go
                continue;
            }
            if (start - leadIn >= to) continue;
            const std::int64_t first = std::max(start - leadIn, from), last = std::min(stop, to);
            if (!piece.reader) {
                const media::ProbeResult probed = media::probe(songFile(plan[k].track));
                if (!probed.ok()) return probed.error;
                std::string error;
                piece.reader = media::AudioReader::open(*probed.info, error);
                if (!piece.reader) return error;
                piece.next = -1;
            }
            if (piece.next != first) {
                if (!piece.reader->seek(kAudioRate.indexAt(plan[k].sourceIn) + (first - start))) return piece.reader->error();
            }
            const auto wanted = static_cast<std::size_t>(last - first);
            pieceScratch_.resize(wanted * kAudioChannels);
            const std::size_t got = piece.reader->read(pieceScratch_.data(), wanted);
            if (!piece.reader->error().empty()) return piece.reader->error();
            piece.next = first + static_cast<std::int64_t>(got);
            constexpr float kQuarterTurn = 1.5707963f;
            const float trim = decibelsToGain(songTrimDb(songFile(plan[k].track)));
            for (std::size_t i = 0; i < got; ++i) {
                const std::int64_t at = first + static_cast<std::int64_t>(i);
                float gain = trim;
                if (at < start) gain *= std::sin(kQuarterTurn * static_cast<float>(at - (start - leadIn)) / static_cast<float>(leadIn));
                if (hasNext && at >= join) gain *= std::cos(kQuarterTurn * static_cast<float>(at - join) / static_cast<float>(fade));
                const auto out = static_cast<std::size_t>(at - from) * kAudioChannels;
                scratch_[out] += pieceScratch_[i * 2] * gain;
                scratch_[out + 1] += pieceScratch_[i * 2 + 1] * gain;
            }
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
        voiceMix_.assign(count * kAudioChannels, 0.0f);
        voiceDepth_.assign(count, 0.0f);
        ++mixCall_;
        if (frame != nextAudioFrame_) {
            // Not continuing from the previous call: reposition everything.
            if (music_ && !music_->seek(kAudioRate.indexAt(timing_.musicIn) + begin)) return music_->error();
            for (auto& [id, player] : players_) player.audioClip = nullptr;
            for (auto& [file, pool] : extraSounds_) {
                for (PooledReader& each : pool.readers) each.next = -1;
            }
            duckLevel_ = 0.0f;
            voiceLevel_ = 0.0f;
            voiceDepthHeld_ = 0.0f;
            voicePower_ = 0.0;
            musicPower_ = 0.0;
            bedGainDb_ = 0.0f;
        }
        nextAudioFrame_ = frame + 1;

        // A dev log can leave the music bed out altogether.
        const bool musicOn = music_ && !(project_.mode == ProjectMode::DevLog && !project_.devlog.musicBed);
        if (!timing_.musicPlan.empty() && musicOn) {
            if (std::string error = readJoinedMusic(begin, count); !error.empty()) return error;
        }
        if (musicOn) {
            std::size_t got = count;
            if (timing_.musicPlan.empty()) {
                got = music_->read(scratch_.data(), count);
                if (!music_->error().empty()) return music_->error();
            }
            const float gain = project_.muted.music ? 0.0f : decibelsToGain(project_.musicGainDb + (timing_.musicPlan.empty() ? songTrimDb(project_.music) : 0.0));
            // The music fades over the last second and a half rather than
            // stopping dead. A loop with no end card runs straight into its
            // own start, so it does not fade.
            const bool loops = timing_.kind == 2 && !cut_->endCard.enabled;
            const std::int64_t last = audioIndexOfFrame(cut_->totalFrames());
            constexpr std::int64_t kFadeOut = 72000;
            for (std::size_t i = 0; i < got; ++i) {
                const std::int64_t remaining = last - (begin + static_cast<std::int64_t>(i));
                const float fade = loops || remaining >= kFadeOut ? 1.0f : std::max(0.0f, static_cast<float>(remaining) / kFadeOut);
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
                const float gain = project_.muted.gameSound ? 0.0f : decibelsToGain(clip->gameAudioGainDb + project_.gameSoundGainDb);
                // A 5 ms fade at each end of the clip prevents clicks at cuts.
                constexpr std::int64_t kFade = 240;
                // Around the shot's blow the sound opens up; the rest of it,
                // which is mostly the game's own music, stays well under.
                const ImpactTiming freeze = impactTiming(*clip);
                const std::optional<std::int64_t> hitAt = freeze.hold > 0 ? std::optional<std::int64_t>(freeze.at) : hitPlace(clip->hitFrame);
                // (Without a song there is nothing for the game's music to fight: the sound plays as recorded.)
                // A shot whose blow was trimmed away, before its start or past its end, stays low throughout.
                const bool hitsOnly = project_.gameHitsOnly && music_ && hitAt.has_value();
                // (Not even for the ring of a blow just before its start: what is not seen is not brought out.)
                const bool opens = hitsOnly && *hitAt >= 0 && *hitAt < clip->durationFrames;
                const std::int64_t hit = opens ? audioIndexOfFrame(clip->timelineFrame + *hitAt) : 0;
                constexpr float kBed = 0.126f, kOpen = 2.5f;  // -18 dB, +8 dB
                for (std::size_t i = 0; i < got; ++i) {
                    const std::int64_t at = begin + static_cast<std::int64_t>(i);
                    const float edge = static_cast<float>(std::min(at - clipBegin, clipEnd - 1 - at)) / kFade;
                    float g = gain * std::clamp(edge, 0.0f, 1.0f);
                    if (hitsOnly) {
                        // Up over 5 ms from 20 ms before the blow, held 180 ms, back over 120 ms.
                        const auto since = static_cast<float>(at - hit);
                        const float open = opens ? std::clamp(std::min((since + 960.0f) / 240.0f, (8640.0f + 5760.0f - since) / 5760.0f), 0.0f, 1.0f) : 0.0f;
                        g *= kBed + (kOpen - kBed) * open;
                    }
                    out[i * 2] += scratch_[i * 2] * g;
                    out[i * 2 + 1] += scratch_[i * 2 + 1] * g;
                }
            }
        }
        // Trailer effects: each is placed by its anchor (see SfxKind).
        duckKey_.assign(count, 0.0f);
        for (std::size_t e = 0; e < cut_->soundEffects.size(); ++e) {
            if (project_.muted.effects) break;
            const SoundEffect& effect = cut_->soundEffects[e];
            // No effect reaches further than a minute from its moment: the others are not even made.
            const std::int64_t moment = audioIndexOfFrame(effect.timelineFrame);
            if (moment + 48000 * 60 < begin || moment - 48000 * 60 > end) continue;
            const audio::SfxSound& sound = effectSound(e);
            const std::int64_t start = moment - sound.anchor;
            const std::int64_t from = std::max(begin, start), to = std::min(end, start + sound.frames());
            const float gain = decibelsToGain(effect.gainDb + project_.effectsGainDb);
            const bool hit = effect.kind == SfxKind::Impact;
            for (std::int64_t at = from; at < to; ++at) {
                const auto in = static_cast<std::size_t>(at - start), o = static_cast<std::size_t>(at - begin);
                effectsMix_[o * 2] += sound.samples[in * 2] * gain;
                effectsMix_[o * 2 + 1] += sound.samples[in * 2 + 1] * gain;
                // Only a hit moves the music aside, and only for its first tenth of a second.
                if (hit && in < 4800) duckKey_[o] = std::max(duckKey_[o], std::max(std::fabs(sound.samples[in * 2]), std::fabs(sound.samples[in * 2 + 1])) * gain);
            }
        }
        // The user's own sounds on the timeline, read as streams from each
        // clip's in-point. Readers are shared per file and reused when one is
        // already where the next clip starts, so a dev log's thousands of
        // voice pieces play from a handful of open files.
        for (const AudioClip& sound : cut_->audioClips) {
            if (project_.muted.sounds) break;
            const std::int64_t clipBegin = audioIndexOfFrame(sound.timelineFrame), clipEnd = audioIndexOfFrame(sound.endFrame());
            const std::int64_t from = std::max(begin, clipBegin), to = std::min(end, clipEnd);
            if (from >= to) continue;
            const std::int64_t sourceAt = kAudioRate.indexAt(sound.sourceIn) + (from - clipBegin);
            media::AudioReader* reader = soundReader(sound.file, sourceAt);
            if (!reader) continue;
            const auto wanted = static_cast<std::size_t>(to - from);
            const std::size_t got = reader->read(scratch_.data(), wanted);
            readerMoved(sound.file, reader, sourceAt + static_cast<std::int64_t>(got));
            const float gain = decibelsToGain(sound.gainDb + project_.soundsGainDb);
            constexpr std::int64_t kFade = 240;  // 5 ms at each end, against clicks
            std::vector<float>& into = sound.duckMusic ? voiceMix_ : out;
            const auto depth = static_cast<float>(sound.duckMusic ? sound.duckDb : 0.0);
            // Pieces that carry straight on in the file (a voice split in two)
            // are not faded, so the join is seamless.
            const bool joinsBefore = continues(sound, true), joinsAfter = continues(sound, false);
            for (std::size_t i = 0; i < got; ++i) {
                const std::int64_t at = from + static_cast<std::int64_t>(i);
                const float fadeIn = joinsBefore ? 1.0f : static_cast<float>(at - clipBegin) / kFade;
                const float fadeOut = joinsAfter ? 1.0f : static_cast<float>(clipEnd - 1 - at) / kFade;
                const float edge = std::clamp(std::min(fadeIn, fadeOut), 0.0f, 1.0f);
                const auto o = static_cast<std::size_t>(at - begin);
                into[o * 2] += scratch_[i * 2] * gain * edge;
                into[o * 2 + 1] += scratch_[i * 2 + 1] * gain * edge;
                voiceDepth_[o] = std::max(voiceDepth_[o], depth);
            }
        }
        // Ducking: the music steps aside by up to 3 dB for the first moment of
        // an impact and is back within a fifth of a second, so the hit cuts
        // through and the music after it is at full level (the drop above
        // all). Whooshes and risers leave the music alone. Under a voice or
        // other ducking sound it drops by that sound's own depth, down fast
        // (5 ms) and back gently (300 ms), so it rises again in the pauses.
        constexpr float kAttack = 1.0f / 240.0f, kRelease = 1.0f / 14400.0f;
        constexpr float kVoiceLevel = 0.08f;  // a speaking voice's peaks reach this
        // A dev log sets its bed against the voice itself: the depth below
        // the voice while it speaks, 12 dB closer in its pauses, and level
        // with it on the cards, whatever the song's own loudness.
        const bool besideVoice = project_.mode == ProjectMode::DevLog;
        constexpr double kVoiceAverage = 1.0 / 48000.0, kMusicAverage = 1.0 / 19200.0;
        for (std::size_t i = 0; i < count; ++i) {
            constexpr float kHitAttack = 1.0f / 96.0f, kHitRelease = 1.0f / 2880.0f, kHitFull = 0.25f;
            const float level = std::min(duckKey_[i], kHitFull);  // no deeper for a louder hit, and no longer
            duckLevel_ += (level - duckLevel_) * (level > duckLevel_ ? kHitAttack : kHitRelease);
            const float duck = 1.0f - 0.29f * std::min(1.0f, duckLevel_ / kHitFull);
            const float voice = std::max(std::fabs(voiceMix_[i * 2]), std::fabs(voiceMix_[i * 2 + 1]));
            voiceLevel_ += (voice - voiceLevel_) * (voice > voiceLevel_ ? kAttack : kRelease);
            if (voiceDepth_[i] > 0.0f) voiceDepthHeld_ = voiceDepth_[i];
            const float speaking = std::min(1.0f, voiceLevel_ / kVoiceLevel);
            float voiceDuck = decibelsToGain(-static_cast<double>(voiceDepthHeld_ * speaking));
            if (besideVoice) {
                const double music2 = 0.5 * (static_cast<double>(musicMix_[i * 2]) * musicMix_[i * 2] +
                                             static_cast<double>(musicMix_[i * 2 + 1]) * musicMix_[i * 2 + 1]);
                musicPower_ += (music2 - musicPower_) * kMusicAverage;
                const double voice2 = 0.5 * (static_cast<double>(voiceMix_[i * 2]) * voiceMix_[i * 2] +
                                             static_cast<double>(voiceMix_[i * 2 + 1]) * voiceMix_[i * 2 + 1]);
                if (speaking >= 0.5f) voicePower_ = voicePower_ > 0.0 ? voicePower_ + (voice2 - voicePower_) * kVoiceAverage : voice2;
                if (voicePower_ > 1e-9 && voiceDepthHeld_ > 0.0f && musicPower_ > 1e-12) {
                    const double depth = voiceDepthHeld_;
                    // Between voice pieces (the cards, the title) the music comes up to the voice's level.
                    const double under = voiceDepth_[i] > 0.0f ? speaking * depth + (1.0 - speaking) * std::max(3.0, depth - 12.0) : 0.0;
                    const double want = std::min(0.0, 10.0 * std::log10(voicePower_ / musicPower_) - under);
                    // Down fast (5 ms), back up gently (300 ms).
                    bedGainDb_ += static_cast<float>((want - bedGainDb_) * (want < bedGainDb_ ? kAttack : kRelease));
                    voiceDuck = decibelsToGain(bedGainDb_);
                }
            }
            const float music = std::min(duck, voiceDuck);
            out[i * 2] += musicMix_[i * 2] * music + effectsMix_[i * 2] + voiceMix_[i * 2];
            out[i * 2 + 1] += musicMix_[i * 2 + 1] * music + effectsMix_[i * 2 + 1] + voiceMix_[i * 2 + 1];
        }
        // For the preview, which is not mastered: keep the sum in range.
        // Export replaces this with loudness normalization and a limiter.
        for (float& sample : out) sample = std::clamp(sample, -4.0f, 4.0f);
        return {};
    }

private:
    std::int64_t audioIndexOfFrame(std::int64_t frame) const { return kAudioRate.indexAt(project_.frameRate.timeOf(frame)); }

    const audio::SfxSound& effectSound(std::size_t index) {
        auto it = effectSounds_.find(index);
        if (it == effectSounds_.end()) {
            // A different variation per effect, but always the same for the same id.
            const SoundEffect& effect = cut_->soundEffects[index];
            std::uint64_t variation = 0;
            for (const char c : effect.id) variation = variation * 131 + static_cast<unsigned char>(c);
            // Recordings take turns in the order the effects come: each is
            // used once before any is used again.
            std::uint64_t turn = 0;
            for (const SoundEffect& other : cut_->soundEffects) {
                if (other.kind == effect.kind && (other.timelineFrame < effect.timelineFrame || (other.timelineFrame == effect.timelineFrame && other.id < effect.id))) ++turn;
            }
            const audio::SfxSound* sound = recordedEffect(effect.kind, turn);
            if (!sound) {
                // Built once and kept: an edit made while playing must not make every effect again.
                const auto key = std::tuple(effect.kind, variation, effect.motion);
                auto made = builtSounds_.find(key);
                if (made == builtSounds_.end()) made = builtSounds_.emplace(key, audio::synthesize(effect.kind, variation, effect.motion)).first;
                sound = &made->second;
            }
            it = effectSounds_.emplace(index, sound).first;
        }
        return *it->second;
    }

    /// One of the user's own recordings for this kind of effect, or an empty
    /// sound when there is none (or it cannot be read; that is reported once).
    const audio::SfxSound* recordedEffect(SfxKind kind, std::uint64_t variation) {
        if (!recordedListed_) {
            recordedListed_ = true;
            // Sounds chosen for this project come first, in the order given.
            for (const ProjectSound& sound : project_.sounds) recordedFiles_[sound.kind].push_back(sound.file);
            std::map<SfxKind, std::vector<std::filesystem::path>> shared;
            std::error_code ec;
            for (std::filesystem::directory_iterator it = options_.soundFolder.empty() ? std::filesystem::directory_iterator{} : std::filesystem::directory_iterator(options_.soundFolder, ec), end; !ec && it != end; it.increment(ec)) {
                std::string name = pathToUtf8(it->path().filename());
                for (char& c : name) {
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                }
                for (const SfxKind each : {SfxKind::Whoosh, SfxKind::Impact, SfxKind::Riser}) {
                    if (name.rfind(audio::sfxFilePrefix(each), 0) == 0 && it->is_regular_file(ec)) shared[each].push_back(it->path());
                }
            }
            // The studio's stock sounds (brand profile) stand in for the kinds
            // the project has none of.
            for (const auto& [each, files] : {std::pair{SfxKind::Whoosh, &brand_.whooshSounds}, std::pair{SfxKind::Impact, &brand_.impactSounds},
                                              std::pair{SfxKind::Riser, &brand_.riserSounds}}) {
                if (recordedFiles_[each].empty()) recordedFiles_[each] = *files;
            }
            // The shared folder fills in only the kinds still without a sound.
            for (auto& [each, files] : shared) {
                std::sort(files.begin(), files.end());
                if (recordedFiles_[each].empty()) recordedFiles_[each] = std::move(files);
            }
        }
        const auto found = recordedFiles_.find(kind);
        if (found == recordedFiles_.end() || found->second.empty()) return nullptr;
        const std::filesystem::path& file = found->second[variation % found->second.size()];
        auto cached = recordedSounds_.find(file);
        if (cached == recordedSounds_.end()) {
            audio::SfxSound sound;
            std::string error;
            const media::ProbeResult probed = media::probe(file);
            if (!probed.ok()) {
                error = probed.error;
            } else if (auto reader = media::AudioReader::open(*probed.info, error)) {
                // Read a little over the ten seconds an effect may last; a riser whole (up to a minute), since its climax may come late.
                std::vector<float> samples(static_cast<std::size_t>(48000) * (kind == SfxKind::Riser ? 60 : 12) * 2);
                const std::size_t got = reader->read(samples.data(), samples.size() / 2);
                samples.resize(got * 2);
                error = reader->error();
                if (error.empty()) sound = audio::prepareRecorded(kind, std::move(samples));
                if (error.empty() && sound.samples.empty()) error = "it is silent";
            }
            if (!error.empty()) report_.warnings.push_back("Sound " + pathToUtf8(file.filename()) + " not used: " + error);
            cached = recordedSounds_.emplace(file, std::move(sound)).first;
        }
        return cached->second.samples.empty() ? nullptr : &cached->second;
    }

    /// `transparent` reports whether the picture has see-through parts. One
    /// that has none is a full picture, not a mark that can sit over footage.
    /// `soften`: a whole picture (no transparency) gets faded edges, so it
    /// sits softly over the footage; a cut-out is left as it is.
    GpuImage loadLogo(const std::filesystem::path& file, const char* what, bool& transparent, bool soften = false) {
        transparent = false;
        if (file.empty()) return {};
        std::string error;
        if (media::isMovieFile(file)) {
            // A moving logo: its first frame now, the rest as it is shown (see animate()).
            Motion motion;
            motion.movie = media::AlphaMovie::open(file, error);
            if (motion.movie) error = motion.movie->frameAt(0.0, motion.pixels);
            if (!motion.movie || !error.empty()) {
                report_.warnings.push_back(std::string(what) + " not used: " + error);
                return {};
            }
            motion.what = what;
            transparent = motion.movie->hasAlpha() && media::hasTransparency(motion.pixels);
            motion.soften = soften && !transparent;
            GpuImage gpu = compositor_.createImage(motion.pixels.width, motion.pixels.height);
            uploadMotion(gpu, motion);
            motions_[gpu.texture.idx] = std::move(motion);
            return gpu;
        }
        media::Image image = media::loadImage(file, error);
        if (image.empty()) {
            report_.warnings.push_back(std::string(what) + " not used: " + error);
            return {};
        }
        transparent = media::hasTransparency(image);
        if (soften && !transparent) media::featherEdges(image, 0.12);
        GpuImage gpu = compositor_.createImage(image.width, image.height);
        compositor_.updateImage(gpu, image);
        return gpu;
    }

    /// A logo that moves: a video with transparency, decoded as it is shown.
    struct Motion {
        std::unique_ptr<media::AlphaMovie> movie;
        media::Image pixels;
        const char* what = "";
        bool soften = false;    // a whole picture with faded edges (a portrait)
        double uploaded = -1.0;  // the movie time now on the graphics card
        bool failed = false;
    };

    void uploadMotion(const GpuImage& gpu, Motion& motion) {
        if (motion.soften) {
            media::Image soft = motion.pixels;
            media::featherEdges(soft, 0.12);
            compositor_.updateImage(gpu, soft);
        } else {
            compositor_.updateImage(gpu, motion.pixels);
        }
        motion.uploaded = motion.movie->shownTime();
    }

    /// Brings a moving logo to `seconds` after it appeared: once through and
    /// then held (`loop` false), or round and round. A still picture is left alone.
    void animate(const GpuImage& image, double seconds, bool loop) {
        if (!image.valid()) return;
        const auto found = motions_.find(image.texture.idx);
        if (found == motions_.end() || found->second.failed) return;
        Motion& motion = found->second;
        const double length = motion.movie->seconds();
        if (loop && length > 0.0) seconds = std::fmod(std::max(seconds, 0.0), length);
        if (const std::string error = motion.movie->frameAt(seconds, motion.pixels); !error.empty()) {
            report_.warnings.push_back(std::string(motion.what) + " stopped moving: " + error);
            motion.failed = true;
            return;
        }
        if (motion.movie->shownTime() != motion.uploaded) uploadMotion(image, motion);
    }

    /// Seconds since timeline frame `start`.
    double secondsSince(std::int64_t start, std::int64_t frame) const {
        return static_cast<double>(frame - start) / project_.frameRate.perSecond();
    }

    void forgetImage(GpuImage& image) {
        if (image.valid()) motions_.erase(image.texture.idx);
        compositor_.destroy(image);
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
        const double offset = clipSourceFrames(clip, frame - clip.timelineFrame) * static_cast<double>(step.ticks());
        return clip.sourceIn + Time{static_cast<Ticks>(std::llround(offset))};
    }

    /// Decodes the picture for `frame` of `clip` and puts it on the GPU.
    std::string uploadClipFrame(const Clip& clip, std::int64_t frame) {
        SourcePlayer& player = players_.at(clip.source);
        if (player.missing) {
            backdrop_ = &player;
            return {};
        }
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
            if (std::string error = player.converter.convert(decoded, color, options_.sourceHeightLimit > 0 ? media::ScaleFilter::Fast : media::ScaleFilter::PixelSharp, player.pixels,
                                                             0, 0, player.pixels.width, player.pixels.height);
                !error.empty()) {
                return error;
            }
            const EdgeTrim& trim = player.source->trim;
            const media::VisibleArea visible{trim.left, trim.top, 1.0 - trim.right, 1.0 - trim.bottom};
            for (const CoverRect& cover : player.source->covers) {
                media::hidePatch(player.pixels, cover.x, cover.y, cover.width, cover.height, visible);
            }
            compositor_.updateImage(player.gpu, player.pixels);
            player.uploadedTime = player.video->sourceTime();
            player.uploaded = true;
        }
        backdrop_ = &player;
        return {};
    }

    std::string drawClip(const Clip& clip, std::int64_t frame, float desaturate = 0.0f, float darken = 1.0f) {
        TransitionLook look = transitionLook(clip, frame);
        addImpactLook(clip, frame, look);
        if (std::string error = uploadClipFrame(clip, look.hold ? clip.timelineFrame : frame); !error.empty()) return error;
        SourcePlayer& player = players_.at(clip.source);

        // A crop that follows its subject is somewhere else on every frame.
        Framing placed = clip.framingFor(options_.preset.aspect);
        // (During a freeze on a hit the crop holds with the picture, and catches up with it.)
        placed.centerX = placed.centerXAt(pictureFrame(clip, frame - clip.timelineFrame));
        // Short of full white a flash burns the picture brighter, as light
        // does: thin white laid over it reads as a gray veil. (A dip to white
        // is a slow fade, and a color flash a tint: those are laid over.)
        if (look.flash > 0.0f && !look.accentFlash && !look.fade) {
            const float solid = std::clamp((look.flash - 0.3f) / 0.5f, 0.0f, 1.0f);
            look.brightness *= 1.0f + 4.0f * look.flash;
            look.flash *= solid * solid * (3.0f - 2.0f * solid);
        }
        FramingResult framing = computeFraming(player.gpu.width, player.gpu.height, player.source->hudCrop, placed, width_, height_,
                                                     player.source->trim);
        const auto rect = [](const Box& b) {
            return RectF{static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.width),
                         static_cast<float>(b.height)};
        };
        // The camera moves inside what the framing shows.
        const std::int64_t shown = pictureFrame(clip, frame - clip.timelineFrame);
        const CameraView camera = cameraView(clip, shown, project_.frameRate.perSecond());
        const Box usable = usableSource(player.gpu.width, player.gpu.height, player.source->hudCrop, player.source->trim);
        framing.source = cameraCrop(framing.source, usable, camera, cameraFocus(clip, options_.preset.aspect, shown));
        look.warp.roll += static_cast<float>(camera.roll);
        addShotLook(clip, frame, look);
        if (look.squash > 0.0f) {
            // The picture closes to a line across the middle.
            const double open = std::max(1.0 - static_cast<double>(look.squash), 0.004);
            framing.target = {framing.target.x, framing.target.y + framing.target.height * (1.0 - open) / 2.0, framing.target.width, framing.target.height * open};
        }
        RectF source = rect(framing.source);
        // Slide and zoom by moving the sampled area; the edge pixels of the
        // usable picture fill whatever would otherwise be empty.
        const float cx = source.x + source.width / 2, cy = source.y + source.height / 2;
        source.width /= look.zoom;
        source.height /= look.zoom;
        source.x = cx - source.width / 2 + look.slideX * source.width;
        source.y = cy - source.height / 2 + look.slideY * source.height;
        ImageEffect effect;
        effect.motionX = look.blurX * source.width;
        effect.motionY = look.blurY * source.height;
        effect.glitch = look.glitch;
        effect.colorSplit = look.colorSplit;
        effect.glitchSeed = static_cast<float>(frame % 97);
        // Whatever the slide, zoom or blur, nothing is read from the edges
        // trimmed off the capture: a hidden HUD stays hidden in a whip pan.
        effect.bounds = rect(usable);
        effect.warp = look.warp;
        effect.warp.kept[0] = toRgba(brand_.primary).r;
        effect.warp.kept[1] = toRgba(brand_.primary).g;
        effect.warp.kept[2] = toRgba(brand_.primary).b;
        // A spotlight's look grades every shot.
        float lookDesaturate = 0.0f, lookDarken = 1.0f;
        if (project_.mode == ProjectMode::Spotlight) {
            if (project_.spotlight.look == SpotlightLook::Metal) lookDesaturate = 0.4f, lookDarken = 0.88f;
            if (project_.spotlight.look == SpotlightLook::Arcade) lookDesaturate = -0.35f;
        }
        effect.desaturate = std::clamp(desaturate + lookDesaturate, -1.0f, 1.0f);
        darken *= lookDarken;

        if (framing.background) {
            compositor_.drawBlurredBackground(player.gpu, rect(framing.backgroundSource), 0.35f * look.brightness * darken * (1.0f - look.squash));
        }
        compositor_.drawImage(player.gpu, source, rect(framing.target),
                              player.source->pixelArt ? ImageFilter::PixelSharp : ImageFilter::Smooth, 1.0f,
                              look.brightness * darken, effect);
        const RgbaF accent = toRgba(brand_.primary);
        const auto pattern = static_cast<float>(frame / 2 % 61);  // drawn lines change every other frame, as if by hand
        if (look.rage > 0.0f) compositor_.drawOverlay(FrameOverlay::Edges, look.rage, 0.0f, accent);
        if (look.speedLines > 0.0f) compositor_.drawOverlay(FrameOverlay::SpeedLines, look.speedLines, pattern, {1, 1, 1, 1});
        if (look.leak > 0.0f) compositor_.drawOverlay(FrameOverlay::LightLeak, look.leak, look.leakAt, {1, 1, 1, 1});
        if (look.splatter > 0.0f) compositor_.drawOverlay(FrameOverlay::Splatter, look.splatter, static_cast<float>(look.cutFrame % 89), accent);
        if (look.squash > 0.5f) {
            const float line = std::max(2.0f, 5.0f * unit_), glow = std::min(1.0f, (look.squash - 0.5f) * 2.5f);
            const float wide = static_cast<float>(width_) * (1.0f - 0.7f * std::max(0.0f, look.squash - 0.9f) / 0.1f);
            compositor_.drawFill({(static_cast<float>(width_) - wide) / 2, (static_cast<float>(height_) - line) / 2, wide, line}, {1, 1, 1, glow});
        }
        if (look.flash > 0.0f) {
            const RgbaF color = look.accentFlash ? toRgba(brand_.primary, look.flash) : RgbaF{1, 1, 1, look.flash};
            compositor_.drawFill({0, 0, static_cast<float>(width_), static_cast<float>(height_)}, color);
        }
        if (look.shutter > 0.0f) {
            // Two black bars meet in the middle; a thin accent line leads each edge.
            const float w = static_cast<float>(width_), h = static_cast<float>(height_);
            const float bar = h * 0.5f * std::min(look.shutter, 1.0f);
            const float edge = std::max(2.0f, 4.0f * unit_);
            compositor_.drawFill({0, 0, w, bar}, {0, 0, 0, 1});
            compositor_.drawFill({0, h - bar, w, bar}, {0, 0, 0, 1});
            if (look.shutter < 1.0f) {
                compositor_.drawFill({0, bar, w, edge}, toRgba(brand_.primary, 1.0f));
                compositor_.drawFill({0, h - bar - edge, w, edge}, toRgba(brand_.primary, 1.0f));
            }
        }
        if (look.blinds > 0.0f) {
            // Six bands, each closing a little after the one above it.
            constexpr int kBands = 6;
            const float w = static_cast<float>(width_), h = static_cast<float>(height_);
            const float slot = h / kBands;
            for (int band = 0; band < kBands; ++band) {
                const float amount = std::clamp(look.blinds * 1.5f - 0.1f * static_cast<float>(band), 0.0f, 1.0f);
                if (amount <= 0.0f) continue;
                // Ceil so closed bands leave no hairline gaps between them.
                const float tall = std::ceil(slot * amount);
                compositor_.drawFill({0, slot * static_cast<float>(band), w, tall}, toRgba(brand_.primary, 1.0f));
            }
        }
        if (look.slash >= 0.0f) {
            // A slanted band in the accent color crosses the frame, widest at the cut.
            const float w = static_cast<float>(width_), h = static_cast<float>(height_);
            const float lean = h * 0.35f;
            const float center = -0.3f * w + 1.6f * w * look.slash;
            const float half = w * 0.18f * std::sin(std::clamp(look.slash, 0.0f, 1.0f) * 3.14159265f);
            const float band[8] = {center - half + lean, 0, center + half + lean, 0, center + half - lean, h, center - half - lean, h};
            compositor_.drawShape(band, toRgba(brand_.primary, 1.0f));
            const float edge = std::max(3.0f, 6.0f * unit_);
            const float line[8] = {center + half + lean, 0, center + half + lean + edge, 0, center + half - lean + edge, h, center + half - lean, h};
            compositor_.drawShape(line, {1, 1, 1, 1});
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
        float colorSplit = 0;
        float brightness = 1.0f;
        bool fade = false;             ///< The flash is a smooth fade to white, not a burst of light.
        bool hold = false;             ///< Show the incoming shot's first picture (hit-stop).
        float slash = -1.0f;           ///< Where a slash wipe's band is, 0 to 1 across the frame; negative: none.
        bool accentFlash = false;      ///< The flash is in the brand's accent color, not white.
        float shutter = 0;             ///< How far black bars have closed from above and below, 0 to 1.
        ImageWarp warp;                ///< The picture bent, turned or broken up.
        float leak = 0, leakAt = 0;    ///< Warm light over the frame, and how far it has crossed.
        float splatter = 0;            ///< How much of the frame drops in the accent color cover, 0 to 1.
        float squash = 0;              ///< How far the picture has closed to a line, 0 to 1.
        float speedLines = 0, rage = 0;
        std::int64_t cutFrame = 0;     ///< Of the transition that is playing.
        float blinds = 0;              ///< How far the accent-colored bands have closed, 0 to 1.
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
        look.cutFrame = cutFrame;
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
            case TransitionType::SlashWipe: look.slash = p; break;
            case TransitionType::Shake:
                if (!outgoing) {
                    // A hard jolt that dies away, never the same twice in a row.
                    const float strength = 0.035f * (1.0f - p) * 2.0f;
                    const auto offset = static_cast<float>(frame - cutFrame);
                    look.slideX = strength * std::sin(offset * 2.7f + 0.5f);
                    look.slideY = strength * 0.7f * std::sin(offset * 3.9f + 1.7f);
                    look.zoom = 1.0f + strength;
                }
                break;
            case TransitionType::RgbSplit: look.colorSplit = nearCut; break;
            case TransitionType::HitStop:
                if (!outgoing) {
                    look.hold = true;
                    if (frame == cutFrame) look.flash = 1.0f;
                }
                break;
            case TransitionType::ZoomThrough:
                // Rush into the old picture, and out of the new one, with a
                // touch of light where the two meet.
                look.zoom = 1.0f + 1.4f * eased;
                look.flash = 0.35f * eased * eased;
                break;
            case TransitionType::ColorFlash:
                look.accentFlash = true;
                look.flash = outgoing ? eased * 0.9f : nearCut * nearCut;
                break;
            case TransitionType::DipToWhite: {
                const float smooth = nearCut * nearCut * (3.0f - 2.0f * nearCut);
                look.flash = smooth;
                look.fade = true;
                break;
            }
            case TransitionType::Strobe:
                // Every other frame flickers white, strongest at the cut.
                if ((frame - cutFrame) % 2 == 0 && nearCut > 0.15f) look.flash = 0.95f * std::sqrt(nearCut);
                break;
            case TransitionType::Shutter: {
                const float smooth = std::min(1.0f, nearCut * 1.15f);
                look.shutter = smooth * smooth * (3.0f - 2.0f * smooth);
                break;
            }
            case TransitionType::Blinds: look.blinds = std::min(1.0f, nearCut * 1.1f); break;
            case TransitionType::DropIn:
                if (outgoing) {
                    // The old picture falls away.
                    look.slideY = -0.6f * eased;
                    look.blurY = 0.5f * nearCut;
                } else {
                    // The new one drops from above and bounces to rest.
                    const float t = std::clamp((p - 0.5f) * 2.0f, 0.0f, 1.0f);
                    const float rest = (1.0f - t) * (1.0f - t);
                    look.slideY = 0.6f * rest * std::cos(t * 3.0f * 3.14159265f);
                    look.blurY = 0.4f * rest;
                }
                break;
            case TransitionType::Impact:
                if (outgoing) {
                    look.zoom = 1.0f + 0.08f * eased;
                } else {
                    const float strength = 0.05f * (1.0f - p) * 2.0f;
                    const auto offset = static_cast<float>(frame - cutFrame);
                    look.slideX = strength * std::sin(offset * 2.9f + 0.3f);
                    look.slideY = strength * 0.7f * std::sin(offset * 4.1f + 1.1f);
                    look.zoom = 1.0f + strength;
                    look.colorSplit = nearCut;
                    look.flash = frame == cutFrame ? 1.0f : nearCut * nearCut * nearCut * nearCut * 0.8f;
                }
                break;
            case TransitionType::Spin: {
                // One turn of the wrist: the roll carries on across the cut.
                const float way = cutFrame % 2 == 0 ? 1.0f : -1.0f;
                look.warp.roll = way * (outgoing ? 1.3f : -1.3f) * eased;
                look.warp.rollBlur = 0.55f * nearCut;
                look.warp.mirror = true;
                look.zoom = 1.0f + 0.45f * eased;
                break;
            }
            case TransitionType::WarpSpeed:
                look.warp.zoomBlur = 0.95f * nearCut;
                look.zoom = outgoing ? 1.0f + 0.9f * eased : 1.0f + 0.5f * eased;
                look.warp.mirror = true;
                look.flash = 0.25f * eased * eased;
                break;
            case TransitionType::Pixelate:
                // From fine to coarse in steps, as the old machines did it.
                look.warp.mosaic = std::round(150.0f * std::pow(0.045f, std::round(nearCut * 7.0f) / 7.0f));
                break;
            case TransitionType::Shockwave:
                if (outgoing) {
                    look.zoom = 1.0f + 0.10f * eased;
                } else {
                    const float t = std::clamp((p - 0.5f) * 2.0f, 0.0f, 1.0f);
                    look.warp.ringRadius = 1.25f * t;
                    look.warp.ringStrength = 0.13f * (1.0f - t);
                    look.warp.mirror = true;
                    look.colorSplit = 0.5f * (1.0f - t) * (1.0f - t);
                    look.flash = frame == cutFrame ? 0.9f : 0.0f;
                }
                break;
            case TransitionType::TapeGlitch:
                look.warp.tape = nearCut;
                look.colorSplit = 0.5f * eased;
                look.slideY = 0.25f * eased * nearCut * (outgoing ? 1.0f : -1.0f);
                look.warp.mirror = true;
                break;
            case TransitionType::Swirl:
                look.warp.swirl = (outgoing ? 5.0f : -5.0f) * eased;
                look.warp.rollBlur = 0.25f * nearCut;
                look.warp.mirror = true;
                look.zoom = 1.0f + 0.25f * eased;
                break;
            case TransitionType::SeamlessSlide: {
                look.slideX = 1.0f * eased * (outgoing ? 1.0f : -1.0f);
                look.blurX = 0.45f * nearCut;
                look.warp.mirror = true;
                break;
            }
            case TransitionType::LightLeak:
                look.leak = std::sin(p * 3.14159265f);
                look.leakAt = p;
                // Bright enough at the cut to hide it.
                look.brightness = 1.0f + 1.2f * eased;
                look.flash = 0.45f * eased * eased;
                look.fade = true;
                break;
            case TransitionType::Shatter:
                look.warp.shatter = outgoing ? eased : 0.8f * eased;
                look.warp.mirror = true;
                look.flash = 0.35f * eased * eased;
                break;
            case TransitionType::Splatter: look.splatter = outgoing ? nearCut * nearCut : nearCut; break;
            case TransitionType::TvOff: {
                const float shut = std::clamp(nearCut * 1.12f, 0.0f, 1.0f);
                look.squash = shut * shut * (3.0f - 2.0f * shut);
                look.brightness = 1.0f + 1.5f * look.squash;
                break;
            }
            case TransitionType::Cut: break;
        }
        return look;
    }

    /// Adds the effect laid over the whole shot.
    void addShotLook(const Clip& clip, std::int64_t frame, TransitionLook& look) const {
        if (clip.look.effect == ShotEffect::None) return;
        const auto strength = static_cast<float>(std::clamp(clip.look.strength, 0.25, 2.0));
        const auto fps = static_cast<float>(project_.frameRate.perSecond());
        const auto seconds = static_cast<float>(frame - clip.timelineFrame) / fps;
        const float full = std::min(strength, 1.0f);
        const float sinceBlow = static_cast<float>(frame - clip.timelineFrame - momentOf(clip)) / fps;
        switch (clip.look.effect) {
            case ShotEffect::None: break;
            case ShotEffect::SpeedLines: look.speedLines = std::min(1.0f, 0.7f * strength); break;
            case ShotEffect::RageEdges:
                // A heartbeat: two knocks and a rest.
                look.rage = std::min(1.0f, strength * (0.38f + 0.35f * std::exp(-6.0f * std::fmod(seconds, 0.8f)) + 0.25f * std::exp(-6.0f * std::fmod(seconds + 0.55f, 0.8f))));
                break;
            case ShotEffect::Shockwave: {
                const float t = sinceBlow / 0.55f;
                if (t < 0.0f || t >= 1.0f) break;
                look.warp.ringRadius = 1.3f * t;
                look.warp.ringStrength = 0.10f * strength * (1.0f - t);
                look.warp.mirror = true;
                break;
            }
            case ShotEffect::OldTape: look.warp.tape = std::max(look.warp.tape, 0.45f * full); break;
            case ShotEffect::Comic: look.warp.comic = full; break;
            case ShotEffect::OneColor: look.warp.oneColor = full; break;
        }
    }

    /// Adds a clip's impact frame to its look: at the hit the picture punches
    /// in, flashes and splits its colors, shakes while it is frozen, and
    /// settles as it catches up.
    static void addImpactLook(const Clip& clip, std::int64_t frame, TransitionLook& look) {
        const ImpactTiming timing = impactTiming(clip);
        const std::int64_t since = frame - clip.timelineFrame - timing.at;
        const std::int64_t whole = timing.hold * 2;  // the freeze and the catching up
        if (timing.hold <= 0 || since < 0 || since >= whole) return;
        const auto strength = static_cast<float>(std::clamp(clip.impact.strength, 0.25, 2.0));
        // 1 at the hit, 0 when the shot runs on as before.
        const float left = 1.0f - static_cast<float>(since) / static_cast<float>(whole);
        const float fading = left * left;
        const auto step = static_cast<float>(since);
        look.zoom *= 1.0f + 0.10f * strength * fading;
        look.slideX += 0.022f * strength * fading * std::sin(step * 2.9f + 0.3f);
        look.slideY += 0.016f * strength * fading * std::sin(step * 4.1f + 1.1f);
        look.colorSplit = std::max(look.colorSplit, std::min(1.0f, 0.8f * strength) * fading);
        // One white frame, then a quick afterglow.
        const float flash = since == 0 ? std::min(1.0f, 0.8f * strength) : since < 4 ? 0.35f * strength * (1.0f - static_cast<float>(since) / 4.0f) : 0.0f;
        look.flash = std::max(look.flash, std::min(flash, 1.0f));
    }

    struct Style {
        graphics::TextStyle text;
        RgbaF fill, outline, shadow;
    };

    Style styleFor(const std::string& name, double scale) const {
        Style style;
        const bool title = name == "title", callout = name == "callout";
        const float size = (title ? 170.0f : callout ? 92.0f : 34.0f) * unit_ * static_cast<float>(scale);
        // Callouts share the titles' heavy face unless they have their own; small print uses the body face.
        style.text.font = title ? brand_.displayFont : callout ? brand_.fontForCallouts() : brand_.bodyFont;
        style.text.size = std::max(size, 4.0f);
        style.text.tracking = title ? 15.0f : callout ? 25.0f : 60.0f;
        style.text.lineSpacing = (title || callout) ? 0.95f : 1.1f;
        style.text.outline = 0.0f;
        // A wide, soft shadow lifts text off busy footage without a hard edge.
        style.text.shadowBlur = size * (title || callout ? 0.22f : 0.30f);
        style.text.shadowOffsetY = size * 0.035f;
        style.text.align = graphics::TextAlign::Center;
        style.fill = toRgba(brand_.text);
        style.outline = toRgba(brand_.shadow, 0.0f);
        style.shadow = toRgba(brand_.shadow, 0.9f);
        return style;
    }

    /// ASCII letters to capitals; display type is set in capitals throughout.
    static std::string upper(std::string text) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return text;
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

    /// The area text and logos stay inside: clear of every platform's own
    /// interface for this output shape (see core/SafeZones.hpp).
    Box safeArea() const {
        const Margins m = options_.safeZones.textMargins(options_.preset.aspect);
        return {width_ * m.left, height_ * m.top, width_ * (1.0 - m.left - m.right), height_ * (1.0 - m.top - m.bottom)};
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

    /// `scale` enlarges the finished text about its center and `offsetY`
    /// moves it; both are for animation and are 1 and 0 at rest.
    void drawTextBlock(const std::string& content, Style style, float centerX, float top, float opacity, bool fitWidth,
                       float scale = 1.0f, float offsetY = 0.0f) {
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
        const float x = std::round(centerX - entry->metrics.blockWidth / 2.0f) + static_cast<float>(entry->metrics.offsetX);
        const float y = std::round(top + offsetY) + static_cast<float>(entry->metrics.offsetY);
        compositor_.drawText(entry->gpu, x, y, style.fill, style.outline, style.shadow, opacity, scale);
        lastBlockHeight_ = entry->metrics.blockHeight;
        lastBlockWidth_ = entry->metrics.blockWidth;
    }

    /// A text block part-way through a Glitch or Wipe arrival; `t` runs from
    /// 0 to 1 over the arrival and beyond 1 the text is simply drawn.
    void drawTextArriving(const std::string& content, const Style& style, float centerX, float top, float opacity,
                          TextAnimation animation, float t, std::int64_t frame) {
        if (t >= 1.0f) {
            drawTextBlock(content, style, centerX, top, opacity, false);
            return;
        }
        const TextEntry* entry = text(content, style);
        if (!entry) return;
        const float x = std::round(centerX - entry->metrics.blockWidth / 2.0f) + static_cast<float>(entry->metrics.offsetX);
        const float y = std::round(top) + static_cast<float>(entry->metrics.offsetY);
        const float w = static_cast<float>(entry->gpu.width), h = static_cast<float>(entry->gpu.height);
        const RgbaF none{0, 0, 0, 0};
        t = std::max(t, 0.0f);
        lastBlockHeight_ = entry->metrics.blockHeight;
        lastBlockWidth_ = entry->metrics.blockWidth;
        if (animation == TextAnimation::Wipe) {
            const float shown = easeOut(t);
            compositor_.drawTextPart(entry->gpu, x, y, 0.0f, 0.0f, shown, 1.0f, 0.0f, style.fill, style.outline, style.shadow, opacity);
            // A bright edge leads the reveal and thins out as it finishes.
            const float edge = std::max(2.0f, std::round(10.0f * unit_ * (1.0f - t)));
            compositor_.drawFill({std::round(x + w * shown), y + h * 0.12f, edge, h * 0.76f}, toRgba(brand_.primary, opacity * (1.0f - t)));
            return;
        }
        // Glitch: horizontal slices jump sideways and flicker, with a ghost
        // in the brand color behind them, and settle as t reaches 1. The
        // pattern changes every other frame and depends only on the frame
        // number, so every render of the same edit is identical.
        constexpr int kSlices = 11;
        const float unsettled = (1.0f - t) * (1.0f - t);
        const auto step = static_cast<std::uint64_t>(frame / 2);
        for (int slice = 0; slice < kSlices; ++slice) {
            std::uint64_t state = (step * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(slice + 1) * 0xBF58476D1CE4E5B9ull);
            const auto next = [&state] {
                state ^= state >> 30;
                state *= 0xBF58476D1CE4E5B9ull;
                state ^= state >> 27;
                state *= 0x94D049BB133111EBull;
                state ^= state >> 31;
                return static_cast<float>(state >> 40) / static_cast<float>(1u << 24);  // 0 to 1
            };
            const float jump = (next() * 2.0f - 1.0f) * unsettled * w * 0.10f;
            const bool hidden = next() < (1.0f - t) * 0.30f;
            const float ghost = (next() * 2.0f - 1.0f) * unsettled * w * 0.06f;
            const float v0 = static_cast<float>(slice) / kSlices, v1 = static_cast<float>(slice + 1) / kSlices;
            compositor_.drawTextPart(entry->gpu, x, y, 0.0f, v0, 1.0f, v1, jump + ghost, toRgba(brand_.primary, 1.0f), none, none,
                                     opacity * 0.7f * (1.0f - t));
            if (!hidden) compositor_.drawTextPart(entry->gpu, x, y, 0.0f, v0, 1.0f, v1, jump, style.fill, style.outline, style.shadow, opacity);
        }
        lastBlockHeight_ = entry->metrics.blockHeight;
        lastBlockWidth_ = entry->metrics.blockWidth;
    }

    /// Where each visible letter of a block sits, relative to the block's
    /// top-left corner, and the letter itself.
    struct LetterPlace {
        std::string letter;
        float x = 0, y = 0;
    };

    const std::vector<LetterPlace>& letterLayout(const std::string& content, const Style& style, const graphics::TextBitmap& block) {
        TextKey key{content, pathToUtf8(style.text.font), static_cast<int>(std::lround(style.text.size * 1000.0f)),
                    style.text.outline > 0.0f};
        const auto found = letterLayouts_.find(key);
        if (found != letterLayouts_.end()) return found->second;
        std::vector<LetterPlace>& places = letterLayouts_[key];
        std::string error;
        const auto lineCount = static_cast<float>(std::count(content.begin(), content.end(), '\n') + 1);
        const float lineHeight = block.blockHeight / lineCount;
        std::size_t lineStart = 0;
        int lineIndex = 0;
        while (lineStart <= content.size()) {
            const std::size_t lineEnd = std::min(content.find('\n', lineStart), content.size());
            const std::string_view line = std::string_view(content).substr(lineStart, lineEnd - lineStart);
            const float lineWidth = rasterizer_.measure(line, style.text, error);
            float left = 0.0f;
            if (style.text.align == graphics::TextAlign::Center) left = (block.blockWidth - lineWidth) / 2.0f;
            if (style.text.align == graphics::TextAlign::Right) left = block.blockWidth - lineWidth;
            std::size_t offset = 0;
            for (const std::string_view letter : splitLetters(line)) {
                if (letter != " " && letter != "\t") {
                    // Where the letter starts in the whole line: the width up to and
                    // including it, less its own width. That counts the letter
                    // spacing and the kerning between it and the one before.
                    const float before = offset == 0 ? 0.0f
                                                     : rasterizer_.measure(line.substr(0, offset + letter.size()), style.text, error) -
                                                           rasterizer_.measure(letter, style.text, error);
                    places.push_back({std::string(letter), left + before, lineHeight * static_cast<float>(lineIndex)});
                }
                offset += letter.size();
            }
            lineStart = lineEnd + 1;
            ++lineIndex;
        }
        return places;
    }

    /// A text block arriving one letter after another, each fading up and
    /// rising into place, `seconds` after it appeared. Once every letter has
    /// landed the block is drawn whole, exactly as it rests.
    void drawTextLetters(const std::string& content, const Style& style, float centerX, float top, float opacity, float seconds) {
        const TextEntry* entry = text(content, style);
        if (!entry) return;
        const graphics::TextBitmap& metrics = entry->metrics;
        const std::vector<LetterPlace>& places = letterLayout(content, style, metrics);
        lastBlockHeight_ = metrics.blockHeight;
        lastBlockWidth_ = metrics.blockWidth;
        if (places.empty() || seconds >= static_cast<float>(lettersLength(places.size()))) {
            drawTextBlock(content, style, centerX, top, opacity, false);
            return;
        }
        const float left = std::round(centerX - metrics.blockWidth / 2.0f), blockTop = std::round(top);
        const float rise = style.text.size * 0.35f;
        for (std::size_t i = 0; i < places.size(); ++i) {
            const auto t = static_cast<float>(letterProgress(i, places.size(), seconds));
            if (t <= 0.0f) continue;
            const TextEntry* letter = text(places[i].letter, style);
            if (!letter) continue;
            const float lift = (1.0f - easeOut(t)) * rise;
            const float x = left + std::round(places[i].x) + static_cast<float>(letter->metrics.offsetX);
            const float y = blockTop + std::round(places[i].y + lift) + static_cast<float>(letter->metrics.offsetY);
            compositor_.drawText(letter->gpu, x, y, style.fill, style.outline, style.shadow, opacity * std::min(1.0f, t * 1.6f),
                                 1.0f + 0.25f * (1.0f - easeOut(t)));
        }
    }

    static float easeOut(float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        const float inverse = 1.0f - t;
        return 1.0f - inverse * inverse * inverse;
    }

    /// The song credit in the bottom-left corner near the start: an accent
    /// bar, then title, artist and album, sliding in and fading out.
    /// How far the credit moves up to stay clear of what else is at the bottom
    /// of the frame while it shows. The same for all of its time: it never jumps.
    float roomBelowCredit(std::int64_t from, std::int64_t to) {
        const Box safe = safeArea();
        float room = 0.0f;
        for (const Overlay& each : cut_->overlays) {
            if (each.timelineFrame >= to || each.endFrame() <= from) continue;
            const Overlay overlay = each.placedFor(options_.preset.aspect);
            if (static_cast<int>(overlay.anchor) / 3 != 2) continue;
            float width = 0.0f, height = 0.0f;
            if (overlay.kind == OverlayKind::Text || overlay.kind == OverlayKind::MoveName) {
                const bool name = overlay.kind == OverlayKind::MoveName;
                const std::string words = name ? upper(overlay.text) : overlay.text;
                const TextEntry* entry = text(words, styleFor(name ? "callout" : overlay.style, overlay.scale));
                if (!entry) continue;
                width = std::min(entry->metrics.blockWidth, static_cast<float>(safe.width));
                height = entry->metrics.blockHeight * width / std::max(entry->metrics.blockWidth, 1.0f);
            } else if (overlay.kind == OverlayKind::StudioLogo || overlay.kind == OverlayKind::GameLogo || overlay.kind == OverlayKind::Picture) {
                height = static_cast<float>((overlay.kind == OverlayKind::Picture ? 432.0 : 160.0) * overlay.scale) * unit_;
            } else {
                continue;
            }
            // Something small in the right corner is not in the way.
            if (static_cast<int>(overlay.anchor) % 3 == 2 && width < static_cast<float>(safe.width) * 0.5f) continue;
            room = std::max(room, height + 56.0f * unit_);
        }
        return std::min(room, static_cast<float>(safe.height) * 0.6f);
    }

    void drawMusicCredit(std::int64_t frame) {
        if (!project_.musicCredit.show || project_.music.empty()) return;
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        // After the opening cards (content notice, studio card), if the
        // edit opens with them.
        std::int64_t openingEnd = 0;
        for (bool grew = true; grew;) {
            grew = false;
            for (const Overlay& overlay : cut_->overlays) {
                const bool card = overlay.kind == OverlayKind::StudioCard || overlay.kind == OverlayKind::Notice;
                if (card && overlay.timelineFrame <= openingEnd && overlay.endFrame() > openingEnd) {
                    openingEnd = overlay.endFrame();
                    grew = true;
                }
            }
        }
        const std::vector<CreditTime> times = creditTimes(timing_.musicPlan, timing_.musicIn, project_.frameRate, openingEnd, cut_->bodyFrames());
        const auto now = std::find_if(times.begin(), times.end(), [&](const CreditTime& time) { return frame >= time.start && frame < time.start + time.frames; });
        if (now == times.end()) return;
        const MusicCredit credit = creditFor(project_, now->track);
        if (!credit.visible()) return;
        const float length = static_cast<float>(now->frames);
        const float local = static_cast<float>(frame - now->start);
        const float in = easeOut(local / (fps * 0.4f));
        const float out = ease((length - local) / (fps * 0.4f));
        const float opacity = std::min(in, 1.0f) * out;

        struct Line {
            const std::string* text;
            const char* style;
            double scale;
            RgbaF fill;
        };
        const std::string title = credit.title.empty() ? std::string{} : "\xE2\x80\x9C" + credit.title + "\xE2\x80\x9D";  // curly quotes
        // All three lines in the body face: the credit is small print, and
        // must not compete with the callouts set in the display face.
        const Line lines[] = {{&title, "small", 1.45, toRgba(brand_.text)},
                              {&credit.artist, "small", 1.0, toRgba(brand_.secondary)},
                              {&credit.album, "small", 0.82, toRgba(brand_.text, 0.8f)}};
        // Measure first: the block is laid out from its bottom edge upwards.
        // A long title, artist or album is set smaller rather than run off
        // the frame (a credit a license asks for must be readable whole).
        const Box safe = safeArea();
        const float barWidth = 8.0f * unit_, barGap = 18.0f * unit_, pad = 16.0f * unit_;
        const float room = static_cast<float>(safe.width) - barWidth - barGap - pad * 1.5f;
        float heights[3] = {0, 0, 0}, widths[3] = {0, 0, 0}, total = 0, fit = 1.0f;
        const float gap = 6.0f * unit_;
        const auto lineStyle = [&](int i) {
            Style style = styleFor(lines[i].style, lines[i].scale * static_cast<double>(fit));
            style.text.align = graphics::TextAlign::Left;
            style.text.tracking = 20.0f;
            return style;
        };
        for (int pass = 0; pass < 2; ++pass) {
            total = 0;
            for (int i = 0; i < 3; ++i) {
                heights[i] = widths[i] = 0;
                if (lines[i].text->empty()) continue;
                if (const TextEntry* entry = text(*lines[i].text, lineStyle(i))) {
                    heights[i] = entry->metrics.blockHeight;
                    widths[i] = entry->metrics.blockWidth;
                    total += heights[i] + gap;
                }
            }
            const float widestLine = std::max({widths[0], widths[1], widths[2]});
            if (pass > 0 || widestLine <= room || room <= 0.0f) break;
            fit = room / widestLine;
        }
        if (total <= 0.0f) return;
        total -= gap;
        const float left = static_cast<float>(safe.x) - (1.0f - in) * 70.0f * unit_;
        const float bottom = static_cast<float>(safe.y + safe.height) - roomBelowCredit(now->start, now->start + now->frames);
        const float top = bottom - total;
        // A dark plate behind the lines keeps them readable over any footage.
        const float widest = std::max({widths[0], widths[1], widths[2]});
        compositor_.drawFill({std::round(left), std::round(top - pad), std::round(barWidth + barGap + widest + pad * 1.5f), std::round(total + pad * 2)},
                             {0, 0, 0, 0.55f * opacity});
        // The bar grows from the middle as the text arrives.
        const float fullBar = total + pad * 2;
        compositor_.drawFill({std::round(left), std::round(top - pad + (fullBar - fullBar * in) / 2.0f), barWidth, fullBar * in}, toRgba(brand_.primary, out));
        float y = top;
        for (int i = 0; i < 3; ++i) {
            if (heights[i] <= 0.0f) continue;
            Style style = lineStyle(i);
            style.fill = lines[i].fill;
            const float x = left + barWidth + barGap;
            drawTextBlock(*lines[i].text, style, x + widths[i] / 2.0f, y, opacity, false);
            y += heights[i] + gap;
        }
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
        // What is there when the video starts (a watermark, a logo, a hook) is
        // whole on its very first frame, the one a viewer and a thumbnail
        // see: it does not fade in, unless an arrival was chosen for it by hand.
        const bool fromTheStart = overlay.animation == TextAnimation::Auto && overlay.timelineFrame == 0;
        const float shown = fromTheStart ? ease(static_cast<float>(overlay.endFrame() - frame) /
                                                std::max(1.0f, static_cast<float>(project_.frameRate.perSecond()) * 0.15f))
                                         : opacity;
        if (overlay.kind == OverlayKind::StudioCard) {
            drawStudioCard(overlay, frame);
            return;
        }
        if (overlay.kind == OverlayKind::Notice) {
            drawNotice(overlay, frame);
            return;
        }
        if (overlay.kind == OverlayKind::TitleCard) {
            drawTitleCard(overlay, frame, opacity);
            return;
        }
        if (overlay.kind == OverlayKind::CharacterCard) {
            drawCharacterCard(overlay, frame, opacity);
            return;
        }
        if (overlay.kind == OverlayKind::ChapterCard) {
            drawChapterCard(overlay, frame, opacity);
            return;
        }
        if (overlay.kind == OverlayKind::ProgressBar) {
            drawProgressBar(overlay, frame, opacity);
            return;
        }
        if (overlay.kind == OverlayKind::Captions) {
            drawCaptions(overlay, frame, opacity);
            return;
        }
        if (overlay.kind == OverlayKind::MoveName) {
            // A lower third: the name rises into place over an accent bar.
            Overlay name = overlay;
            name.kind = OverlayKind::Text;
            name.text = upper(overlay.text);
            name.style = "callout";
            if (name.animation == TextAnimation::Auto) name.animation = TextAnimation::Rise;
            drawOverlay(name, frame);
            return;
        }
        if (overlay.kind == OverlayKind::Picture) {
            const GpuImage& picture = loadPicture(overlay.file, "Picture");
            if (!picture.valid()) return;
            animate(picture, secondsSince(overlay.timelineFrame, frame), true);
            // At size 1 a picture is 40 % of the frame's height, and never wider than the safe area.
            double heightUnits = 432.0 * overlay.scale;
            const double widthUnits = heightUnits * picture.width / picture.height;
            const double limit = static_cast<double>(safeArea().width) / unit_;
            if (widthUnits > limit) heightUnits *= limit / widthUnits;
            const float fps = static_cast<float>(project_.frameRate.perSecond());
            const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f;
            // Slam and Rise mean the same for a picture as for words; anything else fades.
            float alpha = shown;
            if (overlay.animation == TextAnimation::Slam) alpha = std::min(1.0f, local / (fps * 0.07f)) * ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.15f));
            drawLogo(picture, heightUnits, overlay.anchor, alpha);
            return;
        }
        if (overlay.kind != OverlayKind::Text) {
            const bool studio = overlay.kind == OverlayKind::StudioLogo;
            const GpuImage& logo = studio ? studioLogo_ : gameLogo_;
            // A logo without transparency is a whole picture; shown small in
            // a corner it would be a postage stamp, so the name is used instead.
            if (logo.valid() && (!studio || studioLogoTransparent_)) {
                animate(logo, secondsSince(overlay.timelineFrame, frame), true);
                drawLogo(logo, 160.0 * overlay.scale, overlay.anchor, shown);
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
        {
            const auto across = static_cast<float>(width_), down = static_cast<float>(height_);
            shownTexts_.push_back({overlay.id, x / across, y / down, (x + metrics->blockWidth) / across, (y + metrics->blockHeight) / down});
        }
        // Arrival: titles slam in from oversize, callouts rise into place.
        TextAnimation animation = overlay.animation;
        if (animation == TextAnimation::Auto) {
            animation = overlay.style == "title" ? TextAnimation::Slam : overlay.style == "callout" ? TextAnimation::Rise : TextAnimation::Fade;
        }
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        // Words that are there when the video starts (a short video's hook) are
        // whole on its very first frame, the one a viewer and a thumbnail see:
        // they do not arrive, unless an arrival was chosen for them by hand.
        const bool thereFromTheStart = overlay.animation == TextAnimation::Auto && overlay.timelineFrame == 0;
        const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f + (thereFromTheStart ? fps : 0.0f);
        const float leaving = ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.15f));
        // (Their fade in is skipped too; they still fade out.)
        float scale = 1.0f, offsetY = 0.0f, alpha = thereFromTheStart ? leaving : opacity;
        if (animation == TextAnimation::Slam) {
            const float t = local / (fps * 0.18f);
            scale = 1.0f + 0.9f * (1.0f - easeOut(t));
            alpha = std::min(1.0f, t * 2.5f) * leaving;
        } else if (animation == TextAnimation::Rise) {
            const float t = local / (fps * 0.28f);
            offsetY = (1.0f - easeOut(t)) * 40.0f * unit_;
            alpha = std::min(1.0f, t * 1.5f) * leaving;
        }
        if (animation == TextAnimation::Letters) {
            drawTextLetters(overlay.text, style, x + metrics->blockWidth / 2.0f, y, opacity * leaving, local / fps);
        } else if (animation == TextAnimation::Glitch || animation == TextAnimation::Wipe) {
            const float t = local / (fps * (animation == TextAnimation::Glitch ? 0.40f : 0.32f));
            drawTextArriving(overlay.text, style, x + metrics->blockWidth / 2.0f, y, std::min(1.0f, t * 4.0f) * leaving, animation, t, frame);
        } else {
            drawTextBlock(overlay.text, style, x + metrics->blockWidth / 2.0f, y, alpha, false, scale, offsetY);
        }
        if (overlay.style == "callout") {
            // An accent bar wipes out from the center beneath the words.
            const float grow = easeOut((local - fps * 0.08f) / (fps * 0.30f));
            const float barWidth = metrics->blockWidth * 0.62f * grow, barHeight = std::max(2.0f, std::round(7.0f * unit_ * static_cast<float>(overlay.scale)));
            const float center = x + metrics->blockWidth / 2.0f;
            compositor_.drawFill({std::round(center - barWidth / 2.0f), std::round(y + metrics->blockHeight + 6.0f * unit_), barWidth, barHeight},
                                 toRgba(brand_.primary, leaving));
        }
    }

    /// A picture loaded the first time it is shown; one that cannot be read is reported once.
    const GpuImage& loadPicture(const std::filesystem::path& file, const char* what, bool soften = false) {
        auto& cache = soften ? softPictures_ : pictures_;
        auto found = cache.find(file);
        if (found == cache.end()) {
            bool transparent = false;
            found = cache.emplace(file, loadLogo(file, what, transparent, soften)).first;
        }
        return found->second;
    }

    /// The game's logo (or its title) slamming in large over darkened footage.
    void drawTitleCard(const Overlay& overlay, std::int64_t frame, float opacity) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f;
        const float leaving = ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.15f));
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, 0.7f * opacity});
        // A white hit as the logo lands.
        if (const float flash = 1.0f - local / (fps * 0.1f); flash > 0.0f) compositor_.drawFill({0, 0, w, h}, {1, 1, 1, 0.7f * flash});
        const float t = local / (fps * 0.16f);
        const float slam = 1.0f + 0.5f * (1.0f - easeOut(t));
        const float alpha = std::min(1.0f, t * 3.0f) * leaving;
        const Box safe = safeArea();
        float logoBottom = 0.0f;
        animate(gameLogo_, secondsSince(overlay.timelineFrame, frame), false);
        if (gameLogo_.valid()) {
            const float iw = static_cast<float>(gameLogo_.width), ih = static_cast<float>(gameLogo_.height);
            const float fit = std::min(static_cast<float>(safe.width) * 0.75f / iw, static_cast<float>(safe.height) * 0.5f / ih) * slam *
                              static_cast<float>(overlay.scale);
            const float dw = iw * fit, dh = ih * fit;
            // With an episode line the logo moves up a little to make room.
            const float lift = overlay.text.empty() ? 0.0f : h * 0.06f;
            compositor_.drawImage(gameLogo_, {0, 0, iw, ih}, {(w - dw) / 2, (h - dh) / 2 - lift, dw, dh}, ImageFilter::Smooth, alpha);
            logoBottom = (h + dh) / 2 - lift;
        }
        const std::string title = upper(brand_.gameTitle);
        if (logoBottom == 0.0f && !title.empty()) {
            drawTextBlock(title, styleFor("title", 1.3 * overlay.scale), w / 2.0f, h * 0.42f, alpha, true, slam);
            logoBottom = h * 0.42f + lastBlockHeight_;
        }
        // The episode ("Devlog #12") under the title.
        if (!overlay.text.empty()) {
            const float below = logoBottom == 0.0f ? h * 0.45f : logoBottom + 24.0f * unit_;
            Style episode = styleFor("callout", 0.7 * overlay.scale);
            episode.fill = toRgba(brand_.primary);
            drawTextBlock(upper(overlay.text), episode, w / 2.0f, below, alpha, true);
        }
    }

    /// A dev log chapter: a band in the brand color slides across with
    /// "CHAPTER N" over the title. N counts the chapter cards up to this one.
    void drawChapterCard(const Overlay& overlay, std::int64_t frame, float opacity) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f;
        const float leaving = ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.2f));
        const float arrive = easeOut(local / (fps * 0.3f));
        const float textIn = std::clamp(easeOut((local - fps * 0.1f) / (fps * 0.25f)), 0.0f, 1.0f);
        int number = 0;
        for (const Overlay& each : cut_->overlays) {
            if (each.kind == OverlayKind::ChapterCard && each.timelineFrame <= overlay.timelineFrame) ++number;
        }
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, 0.55f * opacity});
        const Box safe = safeArea();
        const float bandHeight = std::min(h * 0.34f, static_cast<float>(safe.height) * 0.5f);
        const float bandY = std::round((h - bandHeight) / 2.0f);
        const RgbaF accent = toRgba(brand_.primary, 0.85f * leaving);
        compositor_.drawFill({0, bandY, std::round(w * arrive), std::round(bandHeight)}, accent);
        const float line = std::max(2.0f, 4.0f * unit_);
        compositor_.drawFill({w * (1.0f - arrive), bandY - line * 2.0f, w * arrive, line}, {1, 1, 1, 0.9f * leaving});
        Style label = styleFor("small", 1.3 * overlay.scale);
        label.fill = toRgba(brand_.text, 0.9f);
        const std::string heading = "CHAPTER " + std::to_string(number);
        const TextEntry* labelEntry = text(heading, label);
        const std::string title = upper(overlay.text);
        Style titleStyle = styleFor("title", 0.8 * overlay.scale);
        if (const TextEntry* entry = title.empty() ? nullptr : text(title, titleStyle);
            entry && entry->metrics.blockWidth > static_cast<float>(safe.width)) {
            titleStyle = styleFor("title", 0.8 * overlay.scale * static_cast<double>(safe.width) / entry->metrics.blockWidth);
        }
        const TextEntry* titleEntry = title.empty() ? nullptr : text(title, titleStyle);
        const float labelHeight = labelEntry ? labelEntry->metrics.blockHeight : 0.0f;
        const float titleHeight = titleEntry ? titleEntry->metrics.blockHeight : 0.0f;
        const float gap = titleEntry ? 10.0f * unit_ : 0.0f;
        float top = bandY + (bandHeight - labelHeight - gap - titleHeight) / 2.0f;
        const float slide = (1.0f - textIn) * w * 0.06f;
        if (labelEntry) drawTextBlock(heading, label, w / 2.0f - slide, top, textIn * leaving, false);
        top += labelHeight + gap;
        if (titleEntry) drawTextBlock(title, titleStyle, w / 2.0f + slide, top, textIn * leaving, false);
    }

    /// The dev log's words as they are said: the phrase being spoken across
    /// the lower part of the frame, the word being said in the brand color
    /// and a little larger. Times come from the sound clip playing the
    /// recording at this frame, so the words stay on the voice through cuts.
    void drawCaptions(const Overlay& overlay, std::int64_t frame, float opacity) {
        const std::vector<CaptionWord>* words = devlogCaptionWords(project_);
        if (!words) return;
        // Phrases are worked out again only when the words change.
        std::uint64_t print = words->size();
        for (const CaptionWord& word : *words) {
            print = print * 1099511628211ull ^ static_cast<std::uint64_t>(word.in.ticks() + 3 * word.out.ticks());
            print = print * 1099511628211ull ^ (word.text.size() + (word.text.empty() ? 0u : static_cast<unsigned char>(word.text.back())));
        }
        if (print != captionPrint_ || captionPhrases_.empty()) {
            captionPhrases_ = captionPhrases(*words);
            captionPrint_ = print;
        }
        const std::optional<Time> heard = recordingTimeAt(*cut_, devlogRecordingFile(project_), project_.frameRate, frame);
        if (!heard) return;
        const std::optional<CaptionMoment> moment = captionAt(*words, captionPhrases_, *heard);
        if (!moment) return;
        const CaptionPhrase& phrase = captionPhrases_[moment->phrase];

        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        const Box safe = safeArea();
        const bool tall = h > w;
        // Big on phones, where captions are read more than heard.
        constexpr float kPop = 1.12f;  // the word being said, a little larger
        Style style = styleFor("callout", (tall ? 0.85 : 0.7) * overlay.scale);
        style.text.tracking = 0.0f;
        style.text.outline = std::max(2.0f, style.text.size * 0.07f);
        style.outline = toRgba(brand_.shadow, 0.95f);
        std::vector<std::string> shown;
        for (std::size_t i = phrase.first; i <= phrase.last; ++i) shown.push_back(upper((*words)[i].text));
        const float room = static_cast<float>(safe.width) * (tall ? 0.9f : 0.92f);
        // Lines that fit across, at most two: the size comes down until they do.
        struct Placed {
            const TextEntry* entry;
            float x;
            int line;
        };
        std::vector<Placed> placed;
        std::vector<float> lineWidths;
        float lineHeight = 0.0f;
        for (int attempt = 0; attempt < 6; ++attempt) {
            placed.clear();
            lineWidths.assign(1, 0.0f);
            lineHeight = 0.0f;
            const float space = style.text.size * 0.22f;
            // Two lines of about the same length read better than one long and one word.
            float whole = 0.0f;
            for (const std::string& word : shown) {
                if (const TextEntry* entry = text(word, style)) whole += entry->metrics.blockWidth * kPop + (whole > 0.0f ? space : 0.0f);
            }
            const float limit = whole > room ? std::min(room, whole * 0.55f) : room;
            for (const std::string& word : shown) {
                const TextEntry* entry = text(word, style);
                if (!entry) continue;
                // Room for the word when it pops, so neighbors never touch.
                const float wordWidth = entry->metrics.blockWidth * kPop;
                float& line = lineWidths.back();
                if (line > 0.0f && line + space + wordWidth > limit) lineWidths.push_back(0.0f);
                float& now = lineWidths.back();
                const float x = now > 0.0f ? now + space : 0.0f;
                placed.push_back({entry, x, static_cast<int>(lineWidths.size()) - 1});
                now = x + wordWidth;
                lineHeight = std::max(lineHeight, entry->metrics.blockHeight);
            }
            const bool fits = lineWidths.size() <= 2 && std::all_of(lineWidths.begin(), lineWidths.end(), [&](float each) { return each <= room; });
            if (fits) break;
            style.text.size *= 0.85f;
            style.text.outline *= 0.85f;
            style.text.shadowBlur *= 0.85f;
            style.text.shadowOffsetY *= 0.85f;
        }
        const float centerY = static_cast<float>(safe.y) + static_cast<float>(safe.height) * (tall ? 0.64f : 0.80f);
        const float leading = lineHeight * 1.05f;
        const float top = std::round(centerY - leading * static_cast<float>(lineWidths.size()) / 2.0f);
        const RgbaF said = toRgba(brand_.primary);
        for (std::size_t i = 0; i < placed.size(); ++i) {
            const Placed& word = placed[i];
            const bool now = phrase.first + i == moment->word;
            const float lineLeft = std::round(w / 2.0f - lineWidths[static_cast<std::size_t>(word.line)] / 2.0f);
            // Each word sits centered in its popped width, so growing keeps it in place.
            const float slack = word.entry->metrics.blockWidth * (kPop - 1.0f) / 2.0f;
            const float x = lineLeft + word.x + slack + static_cast<float>(word.entry->metrics.offsetX);
            const float y = top + leading * static_cast<float>(word.line) + static_cast<float>(word.entry->metrics.offsetY);
            compositor_.drawText(word.entry->gpu, std::round(x), std::round(y), now ? said : style.fill, style.outline, style.shadow, opacity,
                                 now ? kPop : 1.0f);
        }
    }

    /// A thin bar along the bottom of the safe area that fills as the overlay
    /// runs, with a mark where each of the cut's chapters starts.
    void drawProgressBar(const Overlay& overlay, std::int64_t frame, float opacity) {
        const Box safe = safeArea();
        const float thick = std::max(3.0f, std::round(8.0f * unit_ * static_cast<float>(overlay.scale)));
        const float x = static_cast<float>(safe.x), barW = static_cast<float>(safe.width);
        const float y = std::round(static_cast<float>(safe.y + safe.height) - thick);
        const auto span = static_cast<float>(std::max<std::int64_t>(1, overlay.durationFrames));
        const float done = std::clamp(static_cast<float>(frame - overlay.timelineFrame + 1) / span, 0.0f, 1.0f);
        compositor_.drawFill({x, y, barW, thick}, {0, 0, 0, 0.45f * opacity});
        compositor_.drawFill({x, y, std::round(barW * done), thick}, toRgba(brand_.primary, opacity));
        const float mark = std::max(2.0f, std::round(3.0f * unit_));
        for (const Chapter& chapter : cut_->chapters) {
            if (chapter.frame <= overlay.timelineFrame || chapter.frame >= overlay.endFrame()) continue;
            const float at = static_cast<float>(chapter.frame - overlay.timelineFrame) / span;
            compositor_.drawFill({std::round(x + barW * at - mark / 2.0f), y - thick * 0.5f, mark, thick * 2.0f}, {1, 1, 1, 0.85f * opacity});
        }
    }

    /// The character's reveal, in the spotlight's style: the portrait (at
    /// its opacity, with a glow in the accent color) beside the name and the
    /// subtitle. Slash: a slanted band sweeps across. Strip: a band opens from
    /// a line. Freeze: the picture stops and loses its color (see compose).
    /// Torn: a dark sheet tears in from the side with the words on it.
    void drawCharacterCard(const Overlay& overlay, std::int64_t frame, float opacity) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f;
        const float leaving = ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.2f));
        const float arrive = easeOut(local / (fps * 0.35f));
        const float quick = easeOut(local / (fps * 0.22f));
        const Box safe = safeArea();
        const bool tall = h > w;
        const RevealStyle style = project_.spotlight.reveal;
        const RgbaF accent = toRgba(brand_.primary, leaving);
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, (style == RevealStyle::Freeze ? 0.2f : 0.45f) * opacity});

        // Where things go: tall frames stack the portrait over the words;
        // wide ones put the portrait on the left and the words on the right.
        const float bandHeight = h * (tall ? 0.18f : 0.46f);
        const float bandY = tall ? h * 0.54f : (h - bandHeight) / 2.0f;
        const float portraitBoxW = tall ? static_cast<float>(safe.width) * 0.9f : static_cast<float>(safe.width) * 0.45f;
        const float portraitBoxH = tall ? h * 0.42f : static_cast<float>(safe.height) * 0.92f;
        float textWidth = tall ? static_cast<float>(safe.width) : static_cast<float>(safe.width) - portraitBoxW - 40.0f * unit_;
        float textX = tall ? w / 2.0f : static_cast<float>(safe.x + safe.width) - textWidth / 2.0f;
        const float textCenterY = tall ? bandY + bandHeight * 0.5f : h * 0.5f;

        switch (style) {
            case RevealStyle::Slash: {
                // A band at fifteen degrees, sweeping in from the left behind a white edge.
                const float slope = -0.268f;
                const float centerY = textCenterY;
                const auto edge = [&](float x, float offset) { return centerY + (x - w / 2.0f) * slope + offset; };
                const float left = -0.1f * w, right = left + 1.2f * w * arrive;
                const float half = bandHeight * 0.5f;
                const float band[8] = {left, edge(left, -half), right, edge(right, -half), right, edge(right, half), left, edge(left, half)};
                compositor_.drawShape(band, {accent.r, accent.g, accent.b, 0.75f * leaving});
                const float lead = left + 1.2f * w * quick, stripe = std::max(3.0f, bandHeight * 0.05f);
                const float edgeLine[8] = {left, edge(left, -half - stripe * 2), lead, edge(lead, -half - stripe * 2), lead, edge(lead, -half - stripe),
                                           left, edge(left, -half - stripe)};
                compositor_.drawShape(edgeLine, {1, 1, 1, 0.9f * leaving});
                break;
            }
            case RevealStyle::Strip: {
                // A band opens upward and downward from a bright line.
                const float open = bandHeight * arrive;
                const float top = textCenterY - open / 2.0f, line = std::max(2.0f, 4.0f * unit_);
                compositor_.drawFill({0, std::round(top), w, std::round(open)}, {accent.r, accent.g, accent.b, 0.7f * leaving});
                compositor_.drawFill({0, std::round(top - line), w * quick, line}, {1, 1, 1, 0.9f * leaving});
                compositor_.drawFill({w * (1.0f - quick), std::round(top + open), w * quick, line}, {1, 1, 1, 0.9f * leaving});
                break;
            }
            case RevealStyle::Freeze: {
                // A white flash as the picture stops.
                const float flash = std::max(0.0f, 1.0f - local / (fps * 0.12f));
                if (flash > 0.0f) compositor_.drawFill({0, 0, w, h}, {1, 1, 1, 0.8f * flash});
                break;
            }
            case RevealStyle::Torn: {
                // A dark sheet with a ragged edge, torn in from the right (from below in tall frames).
                const float travel = 1.0f - arrive;
                const int teeth = 24;
                const float edgeAt = tall ? h * 0.52f + travel * h * 0.48f : static_cast<float>(safe.x) + portraitBoxW + 0.04f * w + travel * w * 0.55f;
                const float span = tall ? w : h;
                const float depth = 0.05f * (tall ? h : w);
                // A fixed ragged pattern: deep and shallow points in turn, each a little different.
                const auto reach = [](int i) { return (i % 2 == 0 ? 0.15f : 0.65f) + 0.35f * static_cast<float>((i * 7919) % 11) / 10.0f; };
                for (int i = 0; i < teeth; ++i) {
                    const float a = reach(i), b = reach(i + 1);
                    const float s0 = span * static_cast<float>(i) / teeth, s1 = span * static_cast<float>(i + 1) / teeth;
                    const float e0 = edgeAt - depth * a, e1 = edgeAt - depth * b;
                    const float far = tall ? h : w;
                    const float strip = std::max(3.0f, 6.0f * unit_);
                    if (tall) {
                        const float accentPiece[8] = {s0, e0 - strip, s1, e1 - strip, s1, e1, s0, e0};
                        compositor_.drawShape(accentPiece, accent);
                        const float sheet[8] = {s0, e0, s1, e1, s1, far, s0, far};
                        compositor_.drawShape(sheet, {0.05f, 0.05f, 0.06f, 0.92f * leaving});
                    } else {
                        const float accentPiece[8] = {e0 - strip, s0, e0, s0, e1, s1, e1 - strip, s1};
                        compositor_.drawShape(accentPiece, accent);
                        const float sheet[8] = {e0, s0, far, s0, far, s1, e1, s1};
                        compositor_.drawShape(sheet, {0.05f, 0.05f, 0.06f, 0.92f * leaving});
                    }
                }
                // The words ride on the sheet.
                if (tall) {
                    textX = w / 2.0f;
                } else {
                    textWidth = std::min(textWidth, w - edgeAt - static_cast<float>(width_ - safe.x - safe.width) - 30.0f * unit_);
                    textX = edgeAt + 30.0f * unit_ + textWidth / 2.0f;
                }
                break;
            }
        }

        // The portrait, with a glow in the accent color behind it.
        if (!overlay.file.empty()) {
            const GpuImage& portrait = loadPicture(overlay.file, "Portrait", true);
            animate(portrait, secondsSince(overlay.timelineFrame, frame), true);
            if (portrait.valid()) {
                const float iw = static_cast<float>(portrait.width), ih = static_cast<float>(portrait.height);
                const float fit = std::min(portraitBoxW / iw, portraitBoxH / ih);
                float pop = 1.0f, slideX = 0.0f, slideY = 0.0f;
                switch (style) {
                    case RevealStyle::Slash: slideX = -(1.0f - arrive) * w * 0.25f, slideY = (1.0f - arrive) * w * 0.25f * 0.268f; break;
                    case RevealStyle::Strip: slideY = (1.0f - arrive) * h * 0.04f; break;
                    case RevealStyle::Freeze: pop = 1.0f + 0.15f * (1.0f - quick); break;
                    case RevealStyle::Torn: slideX = tall ? 0.0f : -(1.0f - arrive) * w * 0.15f; break;
                }
                const float dw = iw * fit * pop, dh = ih * fit * pop;
                const float cx = (tall ? w / 2.0f : static_cast<float>(safe.x) + portraitBoxW / 2.0f) + slideX;
                const float cy = (tall ? h * 0.53f - ih * fit / 2.0f : h / 2.0f) + slideY;
                const float alpha = static_cast<float>(project_.spotlight.portraitOpacity) * leaving * std::min(1.0f, arrive * 1.5f);
                ImageEffect glow;
                glow.tint = toRgba(brand_.primary, 1.0f);
                for (const float grow : {1.09f, 1.05f, 1.025f}) {
                    compositor_.drawImage(portrait, {0, 0, iw, ih}, {cx - dw * grow / 2.0f, cy - dh * grow / 2.0f, dw * grow, dh * grow},
                                          ImageFilter::Smooth, 0.22f * alpha, 1.0f, glow);
                }
                compositor_.drawImage(portrait, {0, 0, iw, ih}, {std::round(cx - dw / 2.0f), std::round(cy - dh / 2.0f), dw, dh}, ImageFilter::Smooth, alpha);
            } else if (!tall) {
                textWidth = static_cast<float>(safe.width);
                textX = w / 2.0f;
            }
        } else if (!tall && style != RevealStyle::Torn) {
            textWidth = static_cast<float>(safe.width);
            textX = w / 2.0f;
        }

        // A style for `content` no wider than the room beside the portrait.
        const auto fitted = [&](const std::string& content, const char* name, double scale) {
            Style fit = styleFor(name, scale);
            if (const TextEntry* entry = text(content, fit); entry && entry->metrics.blockWidth > textWidth) {
                fit = styleFor(name, scale * textWidth / entry->metrics.blockWidth);
            }
            return fit;
        };
        const float textIn = std::clamp(easeOut((local - fps * 0.12f) / (fps * 0.25f)), 0.0f, 1.0f);
        const std::string name = upper(overlay.text);
        const std::string& subtitle = project_.spotlight.subtitle;
        // Name and subtitle as one block, centered on the band.
        const Style nameStyle = fitted(name, "title", 1.2 * overlay.scale);
        const Style subtitleStyle = fitted(subtitle, "callout", 0.75 * overlay.scale);
        const TextEntry* nameEntry = name.empty() ? nullptr : text(name, nameStyle);
        const TextEntry* subtitleEntry = subtitle.empty() ? nullptr : text(subtitle, subtitleStyle);
        const float nameHeight = nameEntry ? nameEntry->metrics.blockHeight : 0.0f;
        const float subtitleHeight = subtitleEntry ? subtitleEntry->metrics.blockHeight : 0.0f;
        const float gap = nameEntry && subtitleEntry ? 12.0f * unit_ : 0.0f;
        float top = textCenterY - (nameHeight + gap + subtitleHeight) / 2.0f;
        const float textSlide = style == RevealStyle::Slash ? (1.0f - textIn) * w * 0.08f : 0.0f;
        if (nameEntry) {
            drawTextBlock(name, nameStyle, textX + textSlide, top, textIn * leaving, false, 1.0f + 0.4f * (1.0f - textIn));
            top += nameHeight + gap;
        }
        if (subtitleEntry) drawTextBlock(subtitle, subtitleStyle, textX - textSlide, top, textIn * leaving, false);
    }

    /// The studio's logo filling the frame. It appears at once (it opens the
    /// video) and ends on a hard cut, which the editor puts on a downbeat.
    /// `content` with line breaks added so no line is wider than `width`.
    /// Breaks go between words; a word wider than the line keeps a line of
    /// its own. Breaks already in the text are kept.
    std::string wrapText(const std::string& content, const graphics::TextStyle& style, float width) {
        std::string error, out;
        for (std::size_t start = 0; start <= content.size();) {
            const std::size_t end = std::min(content.find('\n', start), content.size());
            std::string line;
            for (std::size_t at = start; at < end;) {
                const std::size_t space = std::min(content.find(' ', at), end);
                const std::string word = content.substr(at, space - at);
                at = space + 1;
                if (word.empty()) continue;
                const std::string longer = line.empty() ? word : line + " " + word;
                if (!line.empty() && rasterizer_.measure(longer, style, error) > width) {
                    out += line + "\n";
                    line = word;
                } else {
                    line = longer;
                }
            }
            out += line;
            if (end < content.size()) out += "\n";
            start = end + 1;
        }
        return out;
    }

    /// The content notice: the brand's rating picture and notice over black,
    /// side by side on a wide frame and one above the other on a square or
    /// tall one. The words fade in after the picture and both fade out.
    void drawNotice(const Overlay& overlay, std::int64_t frame) {
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, 1});
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float local = static_cast<float>(frame - overlay.timelineFrame) + 1.0f;
        const float leaving = ease(static_cast<float>(overlay.endFrame() - frame) / std::max(1.0f, fps * 0.25f));
        const float pictureIn = easeOut(local / (fps * 0.35f)) * leaving;
        const float wordsIn = easeOut((local - fps * 0.15f) / (fps * 0.35f)) * leaving;

        const GpuImage* picture = nullptr;
        if (!brand_.noticeImage.empty()) {
            const GpuImage& loaded = loadPicture(brand_.noticeImage, "Rating picture");
            animate(loaded, secondsSince(overlay.timelineFrame, frame), false);
            if (loaded.valid()) picture = &loaded;
        }
        const Box safe = safeArea();
        const float sw = static_cast<float>(safe.width), sh = static_cast<float>(safe.height);
        const float cx = static_cast<float>(safe.x) + sw / 2.0f, cy = static_cast<float>(safe.y) + sh / 2.0f;
        const bool wide = width_ * 5 > height_ * 6;
        Style style = styleFor("small", wide ? 1.5 : 1.7);
        const float gap = 48.0f * unit_;

        // The picture's size: a good part of the frame's height, never
        // crowding out the words.
        float pw = 0, ph = 0;
        if (picture) {
            const float iw = static_cast<float>(picture->width), ih = static_cast<float>(picture->height);
            // A square frame has room for a larger picture than a tall one.
            const bool tall = height_ * 5 > width_ * 6;
            const float fit = wide ? std::min(sh * 0.46f / ih, sw * 0.28f / iw)
                                   : std::min(sh * (tall ? 0.26f : 0.36f) / ih, sw * 0.5f / iw);
            pw = iw * fit;
            ph = ih * fit;
        }
        std::string words;
        if (!brand_.noticeText.empty()) {
            const float room = picture && wide ? sw - pw - gap : sw * (wide ? 0.7f : 0.9f);
            style.text.align = picture && wide ? graphics::TextAlign::Left : graphics::TextAlign::Center;
            words = wrapText(brand_.noticeText, style.text, room);
        }
        const TextEntry* entry = words.empty() ? nullptr : text(words, style);
        const float tw = entry ? entry->metrics.blockWidth : 0.0f, th = entry ? entry->metrics.blockHeight : 0.0f;
        if (wide) {
            const float total = pw + (picture && entry ? gap : 0.0f) + tw;
            const float left = std::round(cx - total / 2.0f);
            if (picture) {
                compositor_.drawImage(*picture, {0, 0, static_cast<float>(picture->width), static_cast<float>(picture->height)},
                                      {left, std::round(cy - ph / 2.0f), pw, ph}, ImageFilter::Smooth, pictureIn);
            }
            if (entry) drawTextBlock(words, style, left + total - tw / 2.0f, cy - th / 2.0f, wordsIn, false);
        } else {
            const float total = ph + (picture && entry ? gap : 0.0f) + th;
            const float top = std::round(cy - total / 2.0f);
            if (picture) {
                compositor_.drawImage(*picture, {0, 0, static_cast<float>(picture->width), static_cast<float>(picture->height)},
                                      {std::round(cx - pw / 2.0f), top, pw, ph}, ImageFilter::Smooth, pictureIn);
            }
            if (entry) drawTextBlock(words, style, cx, top + total - th, wordsIn, false);
        }
    }

    void drawStudioCard(const Overlay& overlay, std::int64_t frame) {
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, 1});
        if (studioCardBackground_.valid()) {
            const Box whole = usableSource(studioCardBackground_.width, studioCardBackground_.height, 1.0);
            const Box crop = cropToShape(whole, width_, height_, 1.0, 0.5, 0.5);
            compositor_.drawImage(studioCardBackground_, {static_cast<float>(crop.x), static_cast<float>(crop.y), static_cast<float>(crop.width), static_cast<float>(crop.height)},
                                  {0, 0, w, h}, ImageFilter::Smooth);
        }
        if (!studioLogo_.valid()) {
            // No picture: the studio's name, large and widely spaced.
            Style style = styleFor("callout", 1.0);
            style.text.tracking = 120.0f;
            drawTextBlock(upper(brand_.studioName), style, w / 2.0f, h * 0.44f, 1.0f, true);
            return;
        }
        animate(studioLogo_, secondsSince(overlay.timelineFrame, frame), false);
        const float iw = static_cast<float>(studioLogo_.width), ih = static_cast<float>(studioLogo_.height);
        // A slow push-in over the card's life keeps a still picture alive.
        const float life = static_cast<float>(frame - overlay.timelineFrame) / static_cast<float>(std::max<std::int64_t>(overlay.durationFrames, 1));
        const float zoom = 1.0f + 0.05f * life;
        if (!studioLogoTransparent_) {
            // A full picture: fit it whole, over a blurred copy of itself
            // where the frame has a different shape.
            const Box usable = usableSource(studioLogo_.width, studioLogo_.height, 1.0);
            const Box cover = cropToShape(usable, width_, height_, 1.0, 0.5, 0.5);
            const bool sameShape = std::fabs(iw / ih - w / h) < 0.02f;
            if (!sameShape && !studioCardBackground_.valid()) {
                compositor_.drawBlurredBackground(studioLogo_, {static_cast<float>(cover.x), static_cast<float>(cover.y), static_cast<float>(cover.width), static_cast<float>(cover.height)}, 0.45f);
            }
            const float fit = std::min(w / iw, h / ih) * zoom;
            const float dw = iw * fit, dh = ih * fit;
            compositor_.drawImage(studioLogo_, {0, 0, iw, ih}, {(w - dw) / 2, (h - dh) / 2, dw, dh}, ImageFilter::Smooth);
        } else {
            const Box safe = safeArea();
            const float fit = std::min(static_cast<float>(safe.width) * 0.8f / iw, static_cast<float>(safe.height) * 0.6f / ih) * zoom;
            const float dw = iw * fit, dh = ih * fit;
            compositor_.drawImage(studioLogo_, {0, 0, iw, ih}, {(w - dw) / 2, (h - dh) / 2, dw, dh}, ImageFilter::Smooth);
        }
    }

    /// Where the end card's links go. Landscape puts the QR codes in a column
    /// to the right of the title; a square frame puts them under the button;
    /// a tall (phone) video has no room for a code worth scanning, and is
    /// watched on the phone that would scan it, so it shows the short
    /// address and "Link in description" instead.
    struct EndCardLinks {
        std::vector<const Link*> codes;     ///< Shown as QR codes.
        std::vector<const Link*> addresses; ///< Shown as typed addresses (tall frames).
        float columnCenter = 0, columnWidth = 0;  ///< The title, button and studio.
        float beside = 0;       ///< Width of the QR column to the right; 0 if none.
        float underButton = 0;  ///< Height taken under the button.
        float codeSide = 0;     ///< Each QR code, quiet zone included.
        float labelSize = 0;
    };

    EndCardLinks endCardLinks(const Box& safe) {
        EndCardLinks out;
        out.columnCenter = static_cast<float>(safe.x + safe.width / 2.0);
        out.columnWidth = static_cast<float>(safe.width);
        const bool tall = height_ * 5 > width_ * 6;
        const bool wide = width_ * 5 > height_ * 6;
        for (const Link& link : project_.links) {
            if (link.url.empty()) continue;
            if (tall) {
                if (out.addresses.size() < 2) out.addresses.push_back(&link);
            } else if (link.qr && out.codes.size() < 2) {
                if (media::qrCodeSize(fullAddress(link.url)) == 0) {
                    if (warnedLinks_.insert(link.url).second) report_.warnings.push_back("Link too long for a QR code: " + link.url);
                    continue;
                }
                out.codes.push_back(&link);
            }
        }
        const auto safeW = static_cast<float>(safe.width), safeH = static_cast<float>(safe.height);
        out.labelSize = styleFor("small", 0.8).text.size;
        if (!out.codes.empty() && wide) {
            // One code takes 42 % of the height; two sit side by side at 30 %.
            const bool two = out.codes.size() > 1;
            out.codeSide = std::min(safeH * (two ? 0.30f : 0.42f), safeW * (two ? 0.17f : 0.30f));
            out.beside = out.codeSide * (two ? 2.25f : 1.0f) + 40.0f * unit_;
            out.columnWidth = safeW - out.beside - 40.0f * unit_;
            out.columnCenter = static_cast<float>(safe.x) + out.columnWidth / 2.0f;
        } else if (!out.codes.empty()) {
            out.codeSide = std::min(safeH * 0.24f, safeW * (out.codes.size() > 1 ? 0.36f : 0.5f));
            out.underButton = 36.0f * unit_ + out.codeSide + out.labelSize * 1.6f;
        } else if (!out.addresses.empty()) {
            const float line = styleFor("small", 1.0).text.size * 1.35f;
            out.underButton = 36.0f * unit_ + line * static_cast<float>(out.addresses.size()) + out.labelSize * 1.5f;
        }
        return out;
    }

    const GpuImage& qrImage(const std::string& url) {
        auto found = qrImages_.find(url);
        if (found == qrImages_.end()) {
            const media::Image image = media::makeQrCode(fullAddress(url), 1);
            GpuImage gpu;
            if (!image.empty()) {
                gpu = compositor_.createImage(image.width, image.height);
                compositor_.updateImage(gpu, image);
            }
            found = qrImages_.emplace(url, gpu).first;
        }
        return found->second;
    }

    void drawEndCardLinks(const EndCardLinks& links, std::int64_t cardFrame, float top) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        const float arrive = easeOut((static_cast<float>(cardFrame) - fps * 0.45f) / (fps * 0.4f));
        if (arrive <= 0.0f) return;
        const float alpha = std::min(1.0f, arrive * 1.5f);
        Style label = styleFor("small", 0.8);
        label.text.tracking = 60.0f;
        if (!links.addresses.empty()) {
            Style address = styleFor("small", 1.0);
            float y = top + 36.0f * unit_;
            for (const Link* link : links.addresses) {
                // A long address is set smaller rather than run off the frame.
                const std::string words = shortAddress(link->url);
                Style fitted = address;
                std::string error;
                const float wide = rasterizer_.measure(words, fitted.text, error);
                if (wide > links.columnWidth * 0.94f) fitted.text.size *= links.columnWidth * 0.94f / wide;
                drawTextBlock(words, fitted, links.columnCenter, y, alpha, false);
                y += address.text.size * 1.35f;
            }
            label.fill.a *= 0.75f;
            drawTextBlock(upper("Link in description"), label, links.columnCenter, y + label.text.size * 0.2f, alpha, false);
            return;
        }
        if (links.codes.empty()) return;
        const Box safe = safeArea();
        const float side = links.codeSide;
        const float gap = side * 0.25f;
        const float rowWidth = side * static_cast<float>(links.codes.size()) + gap * static_cast<float>(links.codes.size() - 1);
        float x = 0, y = 0;
        if (links.beside > 0.0f) {
            // The QR column, centered on the right of the safe area.
            const float right = static_cast<float>(safe.x + safe.width);
            x = std::min(right - links.beside / 2.0f - rowWidth / 2.0f, right - rowWidth);
            const float block = side + links.labelSize * 1.6f;
            y = static_cast<float>(safe.y) + (static_cast<float>(safe.height) - block) / 2.0f;
        } else {
            x = links.columnCenter - rowWidth / 2.0f;
            y = top + 36.0f * unit_;
        }
        // Scales up into place; a soft shadow lifts the white panel off the footage.
        const float grow = 0.85f + 0.15f * arrive;
        for (const Link* link : links.codes) {
            const GpuImage& code = qrImage(link->url);
            if (code.valid()) {
                const float shown = side * grow;
                const float cx = x + side / 2.0f, cy = y + side / 2.0f;
                const float pad = side * 0.03f;
                compositor_.drawFill({cx - shown / 2 - pad, cy - shown / 2 + pad * 2, shown + pad * 2, shown + pad * 2}, {0, 0, 0, 0.35f * alpha});
                compositor_.drawImage(code, {0, 0, static_cast<float>(code.width), static_cast<float>(code.height)},
                                      {std::round(cx - shown / 2), std::round(cy - shown / 2), std::round(shown), std::round(shown)},
                                      ImageFilter::PixelSharp, alpha);
            }
            // A long label is set smaller rather than run into its neighbor's.
            const std::string words = upper(link->label.empty() ? shortAddress(link->url) : link->label);
            Style fitted = label;
            std::string measureError;
            const float wide = rasterizer_.measure(words, fitted.text, measureError);
            const float labelRoom = links.codes.size() > 1 ? side + gap * 0.6f : std::max(side + gap * 0.6f, links.beside > 0.0f ? links.beside : links.columnWidth);
            if (wide > labelRoom) fitted.text.size *= labelRoom / wide;
            drawTextBlock(words, fitted, x + side / 2.0f, y + side + links.labelSize * 0.45f, alpha, false);
            x += side + gap;
        }
    }

    void drawEndCard(std::int64_t cardFrame) {
        const float fps = static_cast<float>(project_.frameRate.perSecond());
        animate(gameLogo_, secondsSince(0, cardFrame), false);
        animate(studioLogo_, secondsSince(0, cardFrame), false);
        const float w = static_cast<float>(width_), h = static_cast<float>(height_);
        const float appear = ease(static_cast<float>(cardFrame + 1) / (fps * 0.30f));
        const Box safe = safeArea();
        const EndCardLinks links = endCardLinks(safe);
        const float safeWidth = links.columnWidth;

        // Backdrop: the last picture of the edit, blurred and darkened, so the
        // card belongs to the footage instead of cutting to a blank slide.
        const bool keyArt = gameLogo_.valid() && !gameLogoTransparent_;
        if (endCardBackground_.valid()) {
            // The studio's own background picture, filling the frame, sharp.
            const Box whole = usableSource(endCardBackground_.width, endCardBackground_.height, 1.0);
            const Box crop = cropToShape(whole, width_, height_, 1.0, 0.5, 0.5);
            compositor_.drawImage(endCardBackground_, {static_cast<float>(crop.x), static_cast<float>(crop.y), static_cast<float>(crop.width), static_cast<float>(crop.height)},
                                  {0, 0, w, h}, ImageFilter::Smooth);
        } else if (keyArt) {
            // The game's key art is a full picture: a blurred copy of it fills
            // the frame, so the card is one piece whatever its shape.
            const Box whole = usableSource(gameLogo_.width, gameLogo_.height, 1.0);
            const Box crop = cropToShape(whole, width_, height_, 1.0, 0.5, 0.5);
            compositor_.drawBlurredBackground(gameLogo_, {static_cast<float>(crop.x), static_cast<float>(crop.y), static_cast<float>(crop.width), static_cast<float>(crop.height)},
                                              0.55f);
        } else if (backdrop_ && backdrop_->uploaded) {
            const Box usable = usableSource(backdrop_->gpu.width, backdrop_->gpu.height, 1.0, backdrop_->source->trim);
            // A slow push-in keeps the still background alive.
            const double zoom = 1.0 + 0.06 * static_cast<double>(cardFrame) / std::max<double>(1.0, static_cast<double>(cut_->endCard.durationFrames));
            const Box crop = cropToShape(usable, width_, height_, zoom, 0.5, 0.5);
            compositor_.drawBlurredBackground(backdrop_->gpu, {static_cast<float>(crop.x), static_cast<float>(crop.y), static_cast<float>(crop.width), static_cast<float>(crop.height)},
                                              0.20f);
        }
        // Darken further for contrast behind the type. The studio's own
        // background is shown as it was made: barely darkened, no glow.
        const bool ownBackground = endCardBackground_.valid();
        compositor_.drawFill({0, 0, w, h}, {0, 0, 0, ownBackground ? 0.12f : keyArt ? 0.30f : 0.45f});
        const int glowTop = static_cast<int>(h * 0.50f);
        for (int row = ownBackground ? height_ : glowTop; row < height_; row += 2) {
            const float t = static_cast<float>(row - glowTop) / static_cast<float>(height_ - glowTop);
            compositor_.drawFill({0, static_cast<float>(row), w, static_cast<float>(std::min(2, height_ - row))},
                                 toRgba(brand_.primary, 0.38f * t * t * appear));
        }

        const float centerX = links.columnCenter;
        // --- the title: the logo if there is one, otherwise set in type ----
        // Measure the whole stack (title, rule, button, studio) first, shrink
        // the title if the frame is too short for it, and center the stack
        // in the safe area, so the card is balanced top to bottom.
        const float bottom = static_cast<float>(safe.y + safe.height);
        const bool studioMark = studioLogo_.valid() && studioLogoTransparent_;
        const float studioHeight = studioMark ? 100.0f * unit_ : !brand_.studioName.empty() ? 34.0f * 0.85f * 1.3f * unit_ : 0.0f;
        const float studioGap = studioHeight > 0.0f ? 52.0f * unit_ : 0.0f;
        const float slabNominal = 34.0f * 1.55f * unit_ * (1.25f + 1.1f);
        const float belowTitle = (26.0f + 6.0f + 44.0f) * unit_ + slabNominal + links.underButton + studioGap + studioHeight;
        const float available = static_cast<float>(safe.height);
        // A long title reads better on two lines: split at a colon, but only
        // where the frame is not wide (landscape has room for one line).
        std::string title = upper(brand_.gameTitle);
        if (const std::size_t colon = title.find(": "); colon != std::string::npos && title.size() > 12 && width_ < height_ * 5 / 4) {
            title.replace(colon, 2, ":\n");
        }
        float titleScale = 1.0f, titleHeight = 0.0f, logoHeight = 0.0f, logoWidth = 0.0f;
        if (gameLogo_.valid()) {
            // A transparent logo is a mark of modest size; key art is the
            // picture itself and takes all the room there is.
            logoHeight = (keyArt ? 2000.0f : 360.0f) * unit_;
            logoWidth = logoHeight * static_cast<float>(gameLogo_.width) / static_cast<float>(gameLogo_.height);
            const float fit = std::min({1.0f, (keyArt && links.beside == 0.0f ? w : safeWidth) / logoWidth, (available - belowTitle) / logoHeight});
            logoHeight *= std::max(fit, 0.2f);
            logoWidth *= std::max(fit, 0.2f);
            titleHeight = logoHeight;
        } else {
            for (int attempt = 0; attempt < 4; ++attempt) {
                Style style = styleFor("title", titleScale);
                std::string error;
                float widest = 0;
                int lineCount = 0;
                for (std::size_t start = 0; start <= title.size();) {
                    const std::size_t end = std::min(title.find('\n', start), title.size());
                    widest = std::max(widest, rasterizer_.measure(std::string_view(title).substr(start, end - start), style.text, error));
                    ++lineCount;
                    start = end + 1;
                }
                titleHeight = style.text.size * 1.22f * static_cast<float>(lineCount);
                const float fit = std::min(widest > 0 ? safeWidth / widest : 1.0f, (available - belowTitle) / titleHeight);
                if (fit >= 0.999f) break;
                titleScale *= std::max(fit, 0.3f);
            }
        }
        // Centered in the frame itself where the safe area allows it: a
        // vertical video keeps much more room clear at the bottom than at
        // the top, and a stack centered in that would look pushed upwards.
        const float stack = titleHeight + belowTitle;
        float y = std::clamp((h - stack) * 0.5f, static_cast<float>(safe.y), std::max(static_cast<float>(safe.y), bottom - stack));
        float titleWidth = 0;
        const float slam = keyArt ? 1.0f + 0.04f * (1.0f - easeOut(static_cast<float>(cardFrame + 1) / (fps * 0.6f)))
                                  : 1.0f + 0.5f * (1.0f - easeOut(static_cast<float>(cardFrame + 1) / (fps * 0.22f)));
        if (gameLogo_.valid()) {
            const float sw = logoWidth * slam, sh = logoHeight * slam;
            compositor_.drawImage(gameLogo_, {0, 0, static_cast<float>(gameLogo_.width), static_cast<float>(gameLogo_.height)},
                                  {centerX - sw / 2, y + (logoHeight - sh) / 2, sw, sh}, ImageFilter::Smooth, appear);
            y += logoHeight;
            titleWidth = logoWidth;
        } else {
            drawTextBlock(title, styleFor("title", titleScale), centerX, y, appear, false, slam);
            y += lastBlockHeight_;
            titleWidth = lastBlockWidth_;
        }

        // --- an accent rule that draws outwards beneath the title ----
        y += 26.0f * unit_;
        const float rule = easeOut((static_cast<float>(cardFrame) - fps * 0.15f) / (fps * 0.45f));
        const float ruleWidth = std::min(titleWidth * 0.8f, safeWidth) * rule, ruleHeight = std::max(2.0f, std::round(6.0f * unit_));
        compositor_.drawFill({std::round(centerX - ruleWidth / 2), std::round(y), ruleWidth, ruleHeight}, toRgba(brand_.primary));
        y += ruleHeight + 44.0f * unit_;
        const float linksTop = y + slabNominal;
        const float studioTop = linksTop + links.underButton + studioGap;

        // --- the call to action: dark type on a solid slab, like a button ----
        const int ctaIndex = cut_->endCard.callToAction >= 0 &&
                                     cut_->endCard.callToAction < static_cast<int>(brand_.callsToAction.size())
                                 ? cut_->endCard.callToAction
                                 : static_cast<int>(brand_.defaultCallToAction);
        if (!brand_.callsToAction.empty()) {
            const std::string& words = brand_.callsToAction[static_cast<std::size_t>(ctaIndex)];
            Style cta = styleFor("small", 1.55);
            cta.text.tracking = 90.0f;
            cta.fill = toRgba(brand_.shadow);
            cta.shadow = toRgba(brand_.shadow, 0.0f);
            cta.text.shadowBlur = 0.0f;
            cta.text.shadowOffsetY = 0.0f;
            const float arrive = easeOut((static_cast<float>(cardFrame) - fps * 0.35f) / (fps * 0.35f));
            if (arrive > 0.0f) {
                std::string error;
                float textWidth = rasterizer_.measure(words, cta.text, error);
                if (textWidth > safeWidth * 0.86f && textWidth > 0) {
                    const float factor = safeWidth * 0.86f / textWidth;
                    cta.text.size *= factor;
                    textWidth *= factor;
                }
                const float padX = cta.text.size * 0.85f, padY = cta.text.size * 0.55f;
                const float slabWidth = textWidth + padX * 2, slabHeight = cta.text.size * 1.25f + padY * 2;
                const float rise = (1.0f - arrive) * 30.0f * unit_;
                compositor_.drawFill({std::round(centerX - slabWidth / 2), std::round(y + rise), std::round(slabWidth), std::round(slabHeight)},
                                     toRgba(brand_.secondary, std::min(1.0f, arrive * 1.5f)));
                if (const TextEntry* entry = text(words, cta)) {
                    const float textTop = y + rise + (slabHeight - entry->metrics.blockHeight) / 2.0f;
                    drawTextBlock(words, cta, centerX, textTop, std::min(1.0f, arrive * 1.5f), false);
                }
            }
        }

        drawEndCardLinks(links, cardFrame, linksTop);

        // --- the studio, small and widely spaced, at the foot ----
        const float late = ease((static_cast<float>(cardFrame) - fps * 0.5f) / (fps * 0.4f));
        if (studioMark) {
            const float markHeight = studioHeight;
            const float markWidth = markHeight * static_cast<float>(studioLogo_.width) / static_cast<float>(studioLogo_.height);
            compositor_.drawImage(studioLogo_, {0, 0, static_cast<float>(studioLogo_.width), static_cast<float>(studioLogo_.height)},
                                  {std::round(centerX - markWidth / 2), std::round(studioTop), markWidth, markHeight},
                                  ImageFilter::Smooth, late);
        } else if (!brand_.studioName.empty()) {
            Style studio = styleFor("small", 0.85);
            studio.text.tracking = 320.0f;
            studio.fill.a *= 0.85f;
            drawTextBlock(upper(brand_.studioName), studio, centerX, studioTop, late, true);
        }
        if (!brand_.legalLine.empty()) {
            Style legal = styleFor("small", 0.6);
            legal.fill.a *= 0.6f;
            drawTextBlock(brand_.legalLine, legal, centerX, bottom + 8.0f * unit_, late, true);
        }
    }

    const Project& project_;
    CutTiming timing_;  // the cut's music start and plan
    const BrandConfig& brand_;
    const RenderOptions& options_;
    RenderReport& report_;
    const Cut* cut_ = nullptr;
    Compositor compositor_;
    graphics::TextRasterizer rasterizer_;
    std::map<std::string, SourcePlayer> players_;
    std::map<TextKey, TextEntry> texts_;
    std::map<TextKey, std::vector<LetterPlace>> letterLayouts_;
    std::unique_ptr<media::AudioReader> music_;
    struct PieceReader {
        std::unique_ptr<media::AudioReader> reader;
        std::int64_t next = -1;  ///< The joined-music sample the reader is at; -1 if unknown.
    };
    std::vector<MusicPiece> planSeen_;
    std::vector<PieceReader> pieces_;
    std::vector<float> pieceScratch_;
    GpuImage studioLogo_, gameLogo_, endCardBackground_, studioCardBackground_;
    bool studioLogoTransparent_ = false, gameLogoTransparent_ = false;
    std::vector<float> scratch_;
    int width_ = 0, height_ = 0;
    float unit_ = 1.0f;
    std::vector<CaptionPhrase> captionPhrases_;  ///< For the captions, worked out from the words.
    std::uint64_t captionPrint_ = 0;             ///< Which words captionPhrases_ was made from.
    float lastBlockHeight_ = 0, lastBlockWidth_ = 0;
    SourcePlayer* backdrop_ = nullptr;  ///< The capture most recently shown: the end card's background.
    std::int64_t nextAudioFrame_ = -1;
    std::vector<float> musicMix_, effectsMix_;
    std::map<std::filesystem::path, GpuImage> pictures_;
    std::map<std::uint16_t, Motion> motions_;  // moving logos, by their texture
    std::map<std::string, GpuImage> qrImages_;
    std::set<std::string> warnedLinks_;
    std::map<std::filesystem::path, GpuImage> softPictures_;  // portraits: whole pictures with faded edges
    struct PooledReader {
        std::unique_ptr<media::AudioReader> reader;
        std::int64_t next = -1;   ///< The file's sample the reader is positioned at.
        std::uint64_t used = 0;   ///< The mix call that last read from it.
    };
    struct ExtraSound {
        bool tried = false;
        std::optional<media::MediaInfo> info;  ///< Empty when the file cannot be read.
        std::vector<PooledReader> readers;
    };
    std::map<std::filesystem::path, ExtraSound> extraSounds_;
    std::uint64_t mixCall_ = 0;
    std::vector<float> voiceMix_, voiceDepth_;
    float voiceLevel_ = 0.0f, voiceDepthHeld_ = 0.0f;
    double voicePower_ = 0.0, musicPower_ = 0.0;  ///< Running mean squares, for a dev log's bed.
    float bedGainDb_ = 0.0f;

    /// A reader of `file` positioned at `sample`: one already there, else an
    /// idle one moved there, else a new one. Null when the file cannot be read.
    media::AudioReader* soundReader(const std::filesystem::path& file, std::int64_t sample) {
        ExtraSound& sound = extraSounds_[file];
        if (!sound.tried) {
            sound.tried = true;
            const media::ProbeResult probed = media::probe(file);
            if (probed.ok()) {
                sound.info = *probed.info;
            } else {
                report_.warnings.push_back("Sound " + pathToUtf8(file.filename()) + " not used: " + probed.error);
            }
        }
        if (!sound.info) return nullptr;
        for (PooledReader& each : sound.readers) {
            if (each.next == sample && each.used != mixCall_) {
                each.used = mixCall_;
                return each.reader.get();
            }
        }
        for (PooledReader& each : sound.readers) {
            if (each.used == mixCall_) continue;
            if (!each.reader->seek(sample)) continue;
            each.used = mixCall_;
            return each.reader.get();
        }
        constexpr std::size_t kMostReaders = 8;
        if (sound.readers.size() >= kMostReaders) return nullptr;
        std::string error;
        auto reader = media::AudioReader::open(*sound.info, error);
        if (!reader) {
            report_.warnings.push_back("Sound " + pathToUtf8(file.filename()) + " not used: " + error);
            sound.info.reset();
            return nullptr;
        }
        if (sample != 0 && !reader->seek(sample)) return nullptr;
        sound.readers.push_back({std::move(reader), sample, mixCall_});
        return sound.readers.back().reader.get();
    }

    void readerMoved(const std::filesystem::path& file, const media::AudioReader* reader, std::int64_t next) {
        for (PooledReader& each : extraSounds_[file].readers) {
            if (each.reader.get() == reader) each.next = next;
        }
    }

    /// Whether another clip of the same file carries straight on from this
    /// one (`before` false) or into it (`before` true), with no gap in time
    /// or in the file.
    bool continues(const AudioClip& sound, bool before) const {
        for (const AudioClip& other : cut_->audioClips) {
            if (&other == &sound || other.file != sound.file) continue;
            const AudioClip& first = before ? other : sound;
            const AudioClip& second = before ? sound : other;
            if (first.endFrame() != second.timelineFrame) continue;
            const Time firstEnd = first.sourceIn + project_.frameRate.timeOf(first.durationFrames);
            if (firstEnd == second.sourceIn) return true;
        }
        return false;
    }
    std::map<std::size_t, const audio::SfxSound*> effectSounds_;  // into builtSounds_ or recordedSounds_
    std::map<std::tuple<SfxKind, std::uint64_t, SfxMotion>, audio::SfxSound> builtSounds_;
    std::vector<float> duckKey_;
    std::vector<CutRenderer::ShownText> shownTexts_;  ///< On the frame drawn last.
    bool recordedListed_ = false;
    std::map<SfxKind, std::vector<std::filesystem::path>> recordedFiles_;
    std::map<std::filesystem::path, audio::SfxSound> recordedSounds_;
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
bool CutRenderer::update(const Project& project, const BrandConfig& brand) {
    const Renderer::Opened was = impl_->renderer.opened();
    if (!impl_->renderer.fits(was, project, brand)) return false;
    impl_->project = project;
    impl_->brand = brand;
    impl_->renderer.rebind(was);
    return true;
}
std::int64_t CutRenderer::totalFrames() const { return impl_->renderer.totalFrames(); }
std::string CutRenderer::drawFrame(std::int64_t frame, media::Image& out) { return impl_->renderer.drawFrame(frame, out); }
const std::vector<CutRenderer::ShownText>& CutRenderer::shownTexts() const { return impl_->renderer.shownTexts(); }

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
    settings.expectedSeconds = static_cast<double>(last - first) / project.frameRate.perSecond();
    std::string error;
    std::unique_ptr<media::MovieWriter> writer = media::MovieWriter::create(output, settings, error);
    if (!writer) return error;
    report.videoEncoder = writer->videoEncoderName();

    // Sound first: mix the whole range, then master it as one piece, because
    // loudness is a property of the whole program, not of a moment.
    std::vector<float> mixed, audio;
    std::vector<std::size_t> offsets;
    for (std::int64_t frame = first; frame < last; ++frame) {
        if (error = renderer.mixAudio(frame, audio); !error.empty()) return error;
        offsets.push_back(mixed.size());
        // All the room at once: growing bit by bit, an hour of sound would need twice its size.
        if (frame == first) mixed.reserve((audio.size() + 2) * static_cast<std::size_t>(last - first));
        mixed.insert(mixed.end(), audio.begin(), audio.end());
        if (options.progress && (frame - first) % 600 == 599 && !options.progress(0.0)) return "canceled";
    }
    offsets.push_back(mixed.size());
    const audio::LoudnessReport loudness = audio::master(mixed);
    report.loudnessMeasured = loudness.measured;
    report.loudnessLufs = loudness.outputLufs;
    report.truePeakDb = loudness.truePeakDb;
    if (!loudness.measured) {
        // Silent, or nearly: nothing to normalize, but still keep it legal.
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
            if (!options.progress(static_cast<double>(frame + 1 - first) / static_cast<double>(last - first))) return "canceled";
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
