// Round-trip tests for the media layer: everything written is read back and
// compared, frame by frame and sample by sample.

#include "media/AudioReader.hpp"
#include "media/Image.hpp"
#include "media/MediaInfo.hpp"
#include "media/MovieWriter.hpp"
#include "media/Transcode.hpp"
#include "media/VideoReader.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <vector>

using namespace tbr;
using namespace tbr::media;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Several tests feed FFmpeg broken input on purpose; keep its chatter out of the results.
const int kQuiet = (av_log_set_level(AV_LOG_FATAL), 0);

constexpr int kWidth = 320, kHeight = 180;

struct Rgb {
    int r, g, b;
};
// Black and white first: the ends of the range are where range mistakes show.
constexpr Rgb kPatches[] = {{0, 0, 0},     {255, 255, 255}, {128, 128, 128}, {200, 16, 46},
                            {242, 169, 0}, {16, 200, 60},   {30, 60, 220},   {64, 64, 64}};
constexpr int kPatchCount = 8;
constexpr int kIdBits = 12;

/// A picture that identifies itself: the top band holds the frame number in
/// binary as black or white blocks, the rest holds flat color patches.
Image testPicture(int index, int width = kWidth, int height = kHeight) {
    Image image(width, height);
    const int band = height / 3;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::uint8_t* p = image.at(x, y);
            if (y < band) {
                const int bit = x * kIdBits / width;
                const std::uint8_t v = ((index >> bit) & 1) ? 255 : 0;
                p[0] = p[1] = p[2] = v;
            } else {
                const Rgb& c = kPatches[x * kPatchCount / width];
                p[0] = static_cast<std::uint8_t>(c.r);
                p[1] = static_cast<std::uint8_t>(c.g);
                p[2] = static_cast<std::uint8_t>(c.b);
            }
            p[3] = 255;
        }
    }
    return image;
}

int readIndex(const Image& image, int left = 0, int top = 0, int width = -1, int height = -1) {
    if (width < 0) width = image.width;
    if (height < 0) height = image.height;
    int index = 0;
    for (int bit = 0; bit < kIdBits; ++bit) {
        const int x = left + (bit * 2 + 1) * width / (kIdBits * 2);
        const int y = top + height / 6;
        if (image.at(x, y)[1] > 127) index |= 1 << bit;
    }
    return index;
}

/// Largest difference from the expected color at the center of any patch.
int worstPatchError(const Image& image) {
    int worst = 0;
    for (int i = 0; i < kPatchCount; ++i) {
        const int x = (i * 2 + 1) * image.width / (kPatchCount * 2);
        const std::uint8_t* p = image.at(x, image.height * 2 / 3);
        worst = std::max({worst, std::abs(p[0] - kPatches[i].r), std::abs(p[1] - kPatches[i].g),
                          std::abs(p[2] - kPatches[i].b)});
    }
    return worst;
}

/// Deterministic noise in [-0.5, 0.5], exactly representable in 24 bits.
float noise(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<int>(state >> 9) - (1 << 22)) / static_cast<float>(1 << 23);
}

struct TempDir {
    fs::path path;
    TempDir() : path(fs::temp_directory_path() / ("tbr_media_test_" + std::to_string(std::rand()))) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

MovieSettings smallMovie(MovieFormat format, Rate rate) {
    MovieSettings s;
    s.format = format;
    s.speed = EncodeSpeed::Draft;
    s.quality = 12;
    s.width = kWidth;
    s.height = kHeight;
    s.frameRate = rate;
    return s;
}

/// Writes `frames` self-identifying pictures. The sound is silence with a
/// tone that starts exactly on the first sample of frame `toneFrame`.
void writeMovie(const fs::path& file, const MovieSettings& settings, int frames, int toneFrame) {
    std::string error;
    auto writer = MovieWriter::create(file, settings, error);
    INFO(error);
    REQUIRE(writer);
    const std::int64_t toneStart = kAudioRate.indexAt(settings.frameRate.timeOf(toneFrame));
    std::int64_t written = 0;
    std::vector<float> audio;
    for (int i = 0; i < frames; ++i) {
        REQUIRE(writer->writeVideo(testPicture(i)));
        const std::int64_t end = kAudioRate.indexAt(settings.frameRate.timeOf(i + 1));
        audio.clear();
        for (std::int64_t n = written; n < end; ++n) {
            const float v = n >= toneStart
                                ? 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 1000.0 *
                                                                     static_cast<double>(n - toneStart) / 48000.0))
                                : 0.0f;
            audio.push_back(v);
            audio.push_back(v);
        }
        if (settings.audio) REQUIRE(writer->writeAudio(audio));
        written = end;
    }
    REQUIRE(writer->finish());
    REQUIRE(fs::exists(file));
    fs::path part = file;
    part += ".part";
    REQUIRE_FALSE(fs::exists(part));
}

std::vector<float> readAllAudio(const MediaInfo& info) {
    std::string error;
    auto reader = AudioReader::open(info, error);
    INFO(error);
    REQUIRE(reader);
    std::vector<float> all, chunk(4096 * 2);
    for (;;) {
        const std::size_t got = reader->read(chunk.data(), 4096);
        all.insert(all.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got * 2));
        if (got < 4096) break;
    }
    REQUIRE(reader->error().empty());
    return all;
}

Image toImage(AVFrame* frame, const VideoReader& reader, FrameConverter& converter) {
    Image image(frame->width, frame->height);
    const std::string error = converter.convert(frame, {reader.matrix(), reader.range()}, ScaleFilter::PixelSharp,
                                                image, 0, 0, frame->width, frame->height);
    INFO(error);
    REQUIRE(error.empty());
    return image;
}

}  // namespace

TEST_CASE("fitInside keeps the shape and centers", "[media]") {
    CHECK(fitInside(1920, 1080, 3840, 2160).width == 3840);
    CHECK(fitInside(1920, 1080, 3840, 2160).height == 2160);
    const FitRect vertical = fitInside(1920, 1080, 1080, 1920);
    CHECK(vertical.width == 1080);
    CHECK(vertical.height == 608);  // 607.5 rounded to even
    CHECK(vertical.x == 0);
    CHECK(vertical.y == 656);
    const FitRect pillar = fitInside(1080, 1920, 1920, 1080);
    CHECK(pillar.height == 1080);
    CHECK(pillar.width == 608);
    CHECK(pillar.x == 656);
    CHECK(fitInside(0, 0, 100, 100).width == 0);
}

TEST_CASE("H.264 MP4 round trip: every frame, in order, on time, in color", "[media]") {
    TempDir dir;
    const fs::path file = dir.path / "h264.mp4";
    const int frames = 90;
    writeMovie(file, smallMovie(MovieFormat::H264Mp4, rates::fps60), frames, 30);

    const ProbeResult probed = probe(file);
    INFO(probed.error);
    REQUIRE(probed.ok());
    const MediaInfo& info = *probed.info;
    REQUIRE(info.video);
    REQUIRE(info.audio);
    CHECK(info.video->codec == "h264");
    CHECK(info.video->width == kWidth);
    CHECK(info.video->height == kHeight);
    CHECK(info.video->averageRate == rates::fps60);
    CHECK_FALSE(info.video->variableFrameRate);
    CHECK(info.video->matrix == ColorMatrix::BT709);
    CHECK_FALSE(info.video->matrixGuessed);
    CHECK(info.video->range == ColorRange::Limited);
    CHECK_FALSE(info.video->hdr);
    CHECK(info.video->duration == rates::fps60.timeOf(frames));
    CHECK(info.audio->sampleRate == 48000);
    CHECK(info.audio->channels == 2);
    CHECK_THAT(info.describe(), ContainsSubstring("320x180"));

    std::string error;
    auto reader = VideoReader::open(info, error);
    INFO(error);
    REQUIRE(reader);
    FramePtr frame(av_frame_alloc());
    FrameConverter converter;
    Time pts;
    int count = 0, worst = 0;
    while (reader->next(frame.get(), pts)) {
        REQUIRE(pts == rates::fps60.timeOf(count));
        const Image image = toImage(frame.get(), *reader, converter);
        REQUIRE(readIndex(image) == count);
        worst = std::max(worst, worstPatchError(image));
        ++count;
    }
    CHECK(reader->error().empty());
    CHECK(count == frames);
    // Lossy, but flat colors must come back within two code values, and in
    // particular black must not be lifted and white must not be dimmed.
    INFO("worst color error: " << worst);
    CHECK(worst <= 2);

    // The tone must start on the first sample of frame 30. AAC smears an
    // onset by a few dozen samples, a frame is 800.
    const std::vector<float> audio = readAllAudio(info);
    CHECK(audio.size() / 2 == static_cast<std::size_t>(frames) * 800);
    std::int64_t onset = -1;
    for (std::size_t i = 0; i < audio.size() / 2; ++i) {
        if (std::fabs(audio[i * 2]) > 0.1f) {
            onset = static_cast<std::int64_t>(i);
            break;
        }
    }
    INFO("tone onset at sample " << onset);
    CHECK(std::llabs(onset - 30 * 800) <= 64);
}

TEST_CASE("ProRes MOV round trip: 24-bit sound is bit-exact", "[media]") {
    TempDir dir;
    const fs::path file = dir.path / "prores.mov";
    std::string error;
    auto writer = MovieWriter::create(file, smallMovie(MovieFormat::ProResMov, rates::fps30), error);
    INFO(error);
    REQUIRE(writer);
    std::vector<float> sent;
    std::uint32_t state = 7;
    for (int i = 0; i < 30; ++i) {
        REQUIRE(writer->writeVideo(testPicture(i)));
        std::vector<float> chunk;
        for (int n = 0; n < 1600 * 2; ++n) chunk.push_back(noise(state));
        REQUIRE(writer->writeAudio(chunk));
        sent.insert(sent.end(), chunk.begin(), chunk.end());
    }
    REQUIRE(writer->finish());

    const ProbeResult probed = probe(file);
    REQUIRE(probed.ok());
    CHECK(probed.info->video->codec == "prores");
    CHECK(probed.info->audio->codec == "pcm_s24le");

    const std::vector<float> received = readAllAudio(*probed.info);
    REQUIRE(received.size() == sent.size());
    float worstAudio = 0;
    for (std::size_t i = 0; i < sent.size(); ++i) worstAudio = std::max(worstAudio, std::fabs(received[i] - sent[i]));
    CHECK(worstAudio == 0.0f);

    auto reader = VideoReader::open(*probed.info, error);
    REQUIRE(reader);
    FramePtr frame(av_frame_alloc());
    FrameConverter converter;
    Time pts;
    int count = 0, worst = 0;
    while (reader->next(frame.get(), pts)) {
        REQUIRE(pts == rates::fps30.timeOf(count));
        const Image image = toImage(frame.get(), *reader, converter);
        REQUIRE(readIndex(image) == count);
        worst = std::max(worst, worstPatchError(image));
        ++count;
    }
    CHECK(count == 30);
    INFO("worst color error: " << worst);
    CHECK(worst <= 1);

    // Seeking the sound lands on the exact sample.
    auto audio = AudioReader::open(*probed.info, error);
    REQUIRE(audio);
    for (const std::int64_t target : {std::int64_t{0}, std::int64_t{1}, std::int64_t{12345}, std::int64_t{47000}}) {
        REQUIRE(audio->seek(target));
        std::vector<float> chunk(256 * 2);
        const std::size_t got = audio->read(chunk.data(), 256);
        INFO("seek target " << target << ", error: " << audio->error());
        REQUIRE(got == 256);
        for (std::size_t i = 0; i < chunk.size(); ++i) {
            REQUIRE(chunk[i] == sent[static_cast<std::size_t>(target) * 2 + i]);
        }
        CHECK(audio->position() == target + 256);
    }
}

TEST_CASE("a variable frame rate capture is conformed to constant 60 fps", "[media]") {
    TempDir dir;
    const fs::path file = dir.path / "vfr.mp4";
    // Timestamps on a 240 Hz grid with uneven gaps of 3 to 6 ticks.
    MovieSettings settings = smallMovie(MovieFormat::H264Mp4, Rate{240, 1});
    settings.audio = false;
    std::string error;
    auto writer = MovieWriter::create(file, settings, error);
    INFO(error);
    REQUIRE(writer);
    std::vector<Time> stamps;
    std::int64_t slot = 0;
    std::uint32_t state = 3;
    for (int i = 0; i < 80; ++i) {
        REQUIRE(writer->writeVideo(testPicture(i), slot));
        stamps.push_back(Rate{240, 1}.timeOf(slot));
        state = state * 1664525u + 1013904223u;
        slot += 3 + (state >> 30);
    }
    REQUIRE(writer->finish());

    const ProbeResult probed = probe(file);
    REQUIRE(probed.ok());
    CHECK(probed.info->video->variableFrameRate);

    auto reader = VideoReader::open(*probed.info, error);
    REQUIRE(reader);
    ConformedVideo video(std::move(reader), rates::fps60);
    FrameConverter converter;
    const int outFrames = static_cast<int>(rates::fps60.indexAt(stamps.back())) + 5;
    for (int i = 0; i < outFrames; ++i) {
        AVFrame* frame = video.frame(i);
        REQUIRE(frame);
        const Time target = rates::fps60.timeOf(i);
        int expected = 0;
        for (int s = 1; s < static_cast<int>(stamps.size()); ++s) {
            if (std::llabs(stamps[s].ticks() - target.ticks()) < std::llabs(stamps[expected].ticks() - target.ticks())) {
                expected = s;
            }
        }
        const Image image = toImage(frame, video.reader(), converter);
        REQUIRE(readIndex(image) == expected);
        REQUIRE(video.sourceTime() == stamps[expected]);
    }
}

TEST_CASE("transcode: 30 fps landscape to a 60 fps vertical deliverable", "[media]") {
    TempDir dir;
    const fs::path source = dir.path / "source.mp4";
    const int frames = 45;  // 1.5 s
    writeMovie(source, smallMovie(MovieFormat::H264Mp4, rates::fps30), frames, 15);

    TranscodeOptions options;
    options.input = source;
    options.output = dir.path / "vertical.mp4";
    options.movie = smallMovie(MovieFormat::H264Mp4, rates::fps60);
    options.movie.width = 180;
    options.movie.height = 320;
    options.filter = ScaleFilter::PixelSharp;
    double lastProgress = 0;
    options.progress = [&](double p) {
        CHECK(p >= lastProgress);
        lastProgress = p;
        return true;
    };
    TranscodeReport report;
    const std::string error = transcode(options, report);
    INFO(error);
    REQUIRE(error.empty());
    CHECK(lastProgress == 1.0);
    CHECK(report.framesWritten == frames * 2);
    CHECK(report.sourceFramesUsed == frames);
    CHECK(report.audioFramesWritten == frames * 1600);
    CHECK(report.sourceHadAudio);

    const ProbeResult probed = probe(options.output);
    REQUIRE(probed.ok());
    CHECK(probed.info->video->width == 180);
    CHECK(probed.info->video->height == 320);
    CHECK(probed.info->video->averageRate == rates::fps60);
    CHECK(probed.info->video->duration == rates::fps60.timeOf(frames * 2));

    std::string openError;
    auto reader = VideoReader::open(*probed.info, openError);
    REQUIRE(reader);
    FramePtr frame(av_frame_alloc());
    FrameConverter converter;
    Time pts;
    int count = 0;
    const FitRect fit = fitInside(kWidth, kHeight, 180, 320);
    CHECK(fit.width == 180);
    while (reader->next(frame.get(), pts)) {
        const Image image = toImage(frame.get(), *reader, converter);
        // Each source frame appears twice, inside black bars above and below.
        REQUIRE(readIndex(image, fit.x, fit.y, fit.width, fit.height) == count / 2);
        REQUIRE(image.at(90, 4)[1] <= 2);
        REQUIRE(image.at(90, 315)[1] <= 2);
        ++count;
    }
    CHECK(count == frames * 2);

    // The tone began on source frame 15 (0.5 s) and must still begin at 0.5 s.
    const std::vector<float> audio = readAllAudio(*probed.info);
    CHECK(audio.size() / 2 == static_cast<std::size_t>(frames) * 1600);
    std::int64_t onset = -1;
    for (std::size_t i = 0; i < audio.size() / 2; ++i) {
        if (std::fabs(audio[i * 2]) > 0.1f) {
            onset = static_cast<std::int64_t>(i);
            break;
        }
    }
    INFO("tone onset at sample " << onset);
    CHECK(std::llabs(onset - 24000) <= 96);
}

TEST_CASE("failures leave no file behind and say why", "[media]") {
    TempDir dir;
    CHECK_THAT(probe(dir.path / "missing.mp4").error, ContainsSubstring("cannot open"));

    const fs::path junk = dir.path / "junk.mp4";
    { std::FILE* f = std::fopen(junk.string().c_str(), "wb"); std::fputs("this is not a movie", f); std::fclose(f); }
    CHECK_FALSE(probe(junk).ok());

    std::string error;
    MovieSettings odd = smallMovie(MovieFormat::H264Mp4, rates::fps60);
    odd.width = 321;
    CHECK_FALSE(MovieWriter::create(dir.path / "odd.mp4", odd, error));
    CHECK_THAT(error, ContainsSubstring("even"));

    CHECK_FALSE(MovieWriter::create(dir.path / "no_such_folder" / "x.mp4",
                                    smallMovie(MovieFormat::H264Mp4, rates::fps60), error));
    CHECK_THAT(error, ContainsSubstring("cannot write"));

    // A writer that is abandoned removes its partial file.
    const fs::path abandoned = dir.path / "abandoned.mp4";
    {
        auto writer = MovieWriter::create(abandoned, smallMovie(MovieFormat::H264Mp4, rates::fps60), error);
        REQUIRE(writer);
        REQUIRE(writer->writeVideo(testPicture(0)));
    }
    fs::path part = abandoned;
    part += ".part";
    CHECK_FALSE(fs::exists(abandoned));
    CHECK_FALSE(fs::exists(part));

    // A canceled transcode does the same.
    const fs::path source = dir.path / "source.mp4";
    writeMovie(source, smallMovie(MovieFormat::H264Mp4, rates::fps60), 30, 5);
    TranscodeOptions options;
    options.input = source;
    options.output = dir.path / "canceled.mp4";
    options.movie = smallMovie(MovieFormat::H264Mp4, rates::fps60);
    options.progress = [](double) { return false; };
    TranscodeReport report;
    CHECK(transcode(options, report) == "canceled");
    CHECK_FALSE(fs::exists(options.output));
    part = options.output;
    part += ".part";
    CHECK_FALSE(fs::exists(part));

    options.output = source;
    options.progress = nullptr;
    CHECK_THAT(transcode(options, report), ContainsSubstring("is the input file"));
}

TEST_CASE("a whole picture gets soft edges; a cut-out is recognized", "[media]") {
    media::Image image(100, 60);
    for (std::size_t i = 0; i < image.pixels.size(); ++i) image.pixels[i] = 255;
    CHECK_FALSE(media::hasTransparency(image));
    media::featherEdges(image, 0.1);  // a six-pixel band
    CHECK(media::hasTransparency(image));
    CHECK(image.at(0, 30)[3] < 20);         // the edge fades out
    CHECK(image.at(99, 30)[3] < 20);
    CHECK(image.at(50, 0)[3] < 20);
    CHECK(image.at(3, 30)[3] > 60);         // part way in
    CHECK(image.at(3, 30)[3] < 200);
    CHECK(image.at(50, 30)[3] == 255);      // the middle is untouched
    CHECK(image.at(10, 10)[3] == 255);
    CHECK(image.at(50, 30)[0] == 255);      // color is kept
}

TEST_CASE("Size estimate matches the known rates and stays above real files", "[media]") {
    MovieSettings hd;
    hd.width = 1920;
    hd.height = 1080;
    hd.frameRate = rates::fps60;
    // About 37 Mbit/s plus sound: a minute is roughly 290 MB.
    const double h264 = static_cast<double>(estimatedMovieBytes(hd, 60.0));
    CHECK(h264 > 270e6);
    CHECK(h264 < 310e6);
    hd.maxBitRate = 8'000'000;
    CHECK(estimatedMovieBytes(hd, 60.0) < 70'000'000);
    hd.maxBitRate = 0;
    hd.format = MovieFormat::ProResMov;
    hd.frameRate = Rate{30000, 1001};
    // ProRes 422 HQ at 1080p29.97 is nominally 220 Mbit/s: 1.65 GB a minute.
    const double prores = static_cast<double>(estimatedMovieBytes(hd, 60.0));
    CHECK(prores > 1.8e9);
    CHECK(prores < 2.2e9);
    CHECK(estimatedMovieBytes(hd, 0.0) == 0);

    // Real files stay under the estimate: textured pictures that move, at a
    // real output size and the default quality of each format.
    constexpr int w = 1280, h = 720;
    Image grain(w, h);
    std::uint32_t state = 3;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) grain.at(x, y)[0] = static_cast<std::uint8_t>((noise(state) + 0.5f) * 40.0f);
    }
    TempDir dir;
    for (MovieFormat format : {MovieFormat::H264Mp4, MovieFormat::ProResMov}) {
        const fs::path file = dir.path / (format == MovieFormat::ProResMov ? "size.mov" : "size.mp4");
        MovieSettings settings = smallMovie(format, rates::fps30);
        settings.width = w;
        settings.height = h;
        settings.quality = 0;
        settings.speed = EncodeSpeed::Master;
        std::string error;
        auto writer = MovieWriter::create(file, settings, error);
        INFO(error);
        REQUIRE(writer);
        for (int i = 0; i < 30; ++i) {
            Image picture = testPicture(i, w, h);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    std::uint8_t* p = picture.at(x, y);
                    const int g = grain.at((x + i * 7) % w, y)[0] - 20;
                    for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(std::clamp(p[c] + g, 0, 255));
                }
            }
            REQUIRE(writer->writeVideo(picture));
            REQUIRE(writer->writeAudio(std::vector<float>(1600 * 2, 0.0f)));
        }
        REQUIRE(writer->finish());
        INFO(file.filename().string());
        CHECK(static_cast<std::int64_t>(fs::file_size(file)) < estimatedMovieBytes(settings, 1.0));
    }
}

TEST_CASE("A movie too large for the disk is refused before anything is written", "[media]") {
    TempDir dir;
    const fs::path file = dir.path / "huge.mp4";
    MovieSettings settings = smallMovie(MovieFormat::H264Mp4, rates::fps30);
    settings.width = 3840;
    settings.height = 2160;
    // A thousand years of 4K: more than any disk holds.
    settings.expectedSeconds = 1000.0 * 365 * 24 * 3600;
    std::string error;
    auto writer = MovieWriter::create(file, settings, error);
    CHECK_FALSE(writer);
    CHECK(error.find("not enough free disk space") != std::string::npos);
    CHECK(error.find(" GB and ") != std::string::npos);
    CHECK_FALSE(fs::exists(file));
    CHECK_FALSE(fs::exists(fs::path(file) += ".part"));

    // A normal length passes the check.
    settings.expectedSeconds = 1.0;
    writer = MovieWriter::create(file, settings, error);
    INFO(error);
    CHECK(writer);
}

TEST_CASE("a capture whose sound starts after its picture is as long as it is", "[media]") {
    // A two-second MKV (which gives its streams no length of their own) with the sound a tenth of a second late.
    const ProbeResult probed = probe(fs::path(TBR_SOURCE_DIR) / "tests" / "data" / "late_sound.mkv");
    INFO(probed.error);
    REQUIRE(probed.ok());
    CHECK(probed.info->duration.seconds() > 1.9);
    CHECK(probed.info->duration.seconds() < 2.2);
    CHECK(probed.info->video->duration.seconds() > 1.9);
}

TEST_CASE("sound that changes from stereo to mono and to another rate part way plays on", "[media]") {
    // One second of stereo at 48 kHz (440 Hz), then one of mono at 44.1 kHz (660 Hz), in one MP3.
    const ProbeResult probed = probe(fs::path(TBR_SOURCE_DIR) / "tests" / "data" / "stereo_then_mono_44k.mp3");
    REQUIRE(probed.ok());
    std::string error;
    const std::unique_ptr<AudioReader> reader = AudioReader::open(*probed.info, error);
    REQUIRE(reader);
    std::vector<float> all(static_cast<std::size_t>(48000) * 3 * 2);
    const std::size_t got = reader->read(all.data(), 48000 * 3);
    CHECK(reader->error().empty());
    CHECK(got > 48000 * 19 / 10);
    CHECK(got < 48000 * 22 / 10);
    // The pitch of each half, from how often the left channel crosses zero.
    const auto pitch = [&](std::size_t from, std::size_t to) {
        int crossings = 0;
        for (std::size_t i = from + 1; i < to; ++i) crossings += (all[i * 2] < 0) != (all[(i - 1) * 2] < 0);
        return crossings * 48000.0 / (2.0 * static_cast<double>(to - from));
    };
    CHECK(pitch(4800, 43200) == Catch::Approx(440.0).margin(8.0));
    CHECK(pitch(got - 38400, got - 4800) == Catch::Approx(660.0).margin(10.0));
    // Mono is the same in both speakers.
    CHECK(all[(got - 10000) * 2] == Catch::Approx(all[(got - 10000) * 2 + 1]).margin(1e-4));
}
