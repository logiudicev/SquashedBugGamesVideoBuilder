#include "media/Transcode.hpp"

#include "core/PathText.hpp"
#include "media/AudioReader.hpp"
#include "media/VideoReader.hpp"

#include <algorithm>
#include <system_error>
#include <vector>

namespace tbr::media {

std::string transcode(const TranscodeOptions& options, TranscodeReport& report) {
    report = {};
    const ProbeResult probed = probe(options.input);
    if (!probed.ok()) return probed.error;
    const MediaInfo& info = *probed.info;
    if (!info.video) return pathToUtf8(options.input) + ": the file has no video";

    std::error_code ec;
    if (std::filesystem::exists(options.output, ec) && std::filesystem::equivalent(options.input, options.output, ec)) {
        return "the output file is the input file";
    }

    std::string error;
    std::unique_ptr<VideoReader> videoReader = VideoReader::open(info, error);
    if (!videoReader) return error;
    std::unique_ptr<AudioReader> audioReader;
    if (info.audio && options.movie.audio) {
        audioReader = AudioReader::open(info, error);
        if (!audioReader) return error;
        report.sourceHadAudio = true;
    }

    const Rate rate = options.movie.frameRate;
    if (!rate.exact()) return "the output frame rate cannot be represented exactly";
    // Enough output frames to cover the source's whole duration.
    const Time duration = info.video->duration;
    const std::int64_t frameCount = duration > Time{} ? rate.indexAt(duration - Time{1}) + 1 : 0;
    if (frameCount <= 0) return pathToUtf8(options.input) + ": the video has no duration";

    MovieSettings movie = options.movie;
    movie.expectedSeconds = static_cast<double>(frameCount) / rate.perSecond();
    std::unique_ptr<MovieWriter> writer = MovieWriter::create(options.output, movie, error);
    if (!writer) return error;
    report.videoEncoder = writer->videoEncoderName();

    ConformedVideo video(std::move(videoReader), rate);
    FrameConverter converter;
    Image canvas(options.movie.width, options.movie.height);
    canvas.clearBlack();
    const FitRect fit = fitInside(info.video->width, info.video->height, canvas.width, canvas.height);
    const ColorInterpretation color{info.video->matrix, info.video->range};

    std::vector<float> audio;
    std::int64_t audioWritten = 0;
    const AVFrame* lastConverted = nullptr;
    Time lastConvertedTime{};

    for (std::int64_t index = 0; index < frameCount; ++index) {
        AVFrame* frame = video.frame(index);
        if (!frame) {
            const std::string& why = video.reader().error();
            return why.empty() ? pathToUtf8(options.input) + ": the video has no frames" : why;
        }
        // A held or repeated frame needs no new conversion.
        if (frame != lastConverted || video.sourceTime() != lastConvertedTime) {
            if (error = converter.convert(frame, color, options.filter, canvas, fit.x, fit.y, fit.width, fit.height);
                !error.empty()) {
                return error;
            }
            lastConverted = frame;
            lastConvertedTime = video.sourceTime();
        }
        if (!writer->writeVideo(canvas)) return writer->error();

        if (options.movie.audio) {
            // Sound up to the end of this picture, so the file stays interleaved.
            const std::int64_t audioEnd = kAudioRate.indexAt(rate.timeOf(index + 1));
            const auto need = static_cast<std::size_t>(audioEnd - audioWritten);
            audio.assign(need * kAudioChannels, 0.0f);
            if (audioReader) {
                // A short read leaves the rest silent: the source's sound ended.
                (void)audioReader->read(audio.data(), need);
                if (!audioReader->error().empty()) return audioReader->error();
            }
            if (!writer->writeAudio(audio)) return writer->error();
            audioWritten = audioEnd;
        }
        if (options.progress && (index % 15 == 0 || index + 1 == frameCount)) {
            if (!options.progress(static_cast<double>(index + 1) / static_cast<double>(frameCount))) {
                return "canceled";
            }
        }
    }
    if (!video.reader().error().empty()) return video.reader().error();
    if (!writer->finish()) return writer->error();

    report.framesWritten = writer->videoFramesWritten();
    report.sourceFramesUsed = video.distinctFrames();
    report.audioFramesWritten = writer->audioFramesWritten();
    return {};
}

}  // namespace tbr::media
