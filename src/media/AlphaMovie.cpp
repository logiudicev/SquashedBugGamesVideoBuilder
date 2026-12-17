#include "media/AlphaMovie.hpp"

#include "core/PathText.hpp"
#include "media/FFmpeg.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>

namespace tbr::media {

bool isMovieFile(const std::filesystem::path& file) {
    std::string extension = pathToUtf8(file.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* each : {".webm", ".mov", ".mp4", ".m4v", ".mkv", ".avi", ".gif", ".apng"}) {
        if (extension == each) return true;
    }
    return false;
}

namespace {

constexpr std::int64_t kNoTime = AV_NOPTS_VALUE;

std::int64_t frameStamp(const AVFrame* frame) {
    return frame->best_effort_timestamp != kNoTime ? frame->best_effort_timestamp : frame->pts;
}

}  // namespace

struct AlphaMovie::State {
    std::filesystem::path file;
    FormatInputPtr format;
    AVStream* stream = nullptr;
    int index = -1;
    CodecContextPtr picture, alpha;  // alpha: the second stream of a WebM with transparency
    PacketPtr packet, alphaPacket;
    std::deque<FramePtr> pictures, alphas;
    bool sentEnd = false;
    std::int64_t origin = kNoTime;
    FramePtr shown, shownAlpha, next, nextAlpha;
    double nextTime = 0.0;
    bool haveNext = false;
    double convertedTime = -1.0;
    ColorInterpretation color;
    FrameConverter converter;

    double secondsOf(std::int64_t stamp) const {
        if (stamp == kNoTime || origin == kNoTime) return 0.0;
        return static_cast<double>(stamp - origin) * av_q2d(stream->time_base);
    }
};

namespace {

/// Opens the decoder for a stream's parameters, one thread so that each
/// packet's picture comes out at once (the two WebM streams stay in step).
CodecContextPtr openDecoder(const AVCodecParameters* parameters, std::string& error) {
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (!decoder) {
        error = "no decoder for this kind of video in this build";
        return {};
    }
    CodecContextPtr codec(avcodec_alloc_context3(decoder));
    if (!codec) {
        error = "out of memory";
        return {};
    }
    avcodec_parameters_to_context(codec.get(), parameters);
    codec->thread_count = 1;
    codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (const int code = avcodec_open2(codec.get(), decoder, nullptr); code < 0) {
        error = "cannot decode: " + errorText(code);
        return {};
    }
    return codec;
}

void receiveAll(AVCodecContext* codec, std::deque<FramePtr>& into) {
    while (true) {
        FramePtr frame(av_frame_alloc());
        if (!frame || avcodec_receive_frame(codec, frame.get()) != 0) return;
        into.push_back(std::move(frame));
    }
}

}  // namespace

AlphaMovie::~AlphaMovie() = default;

std::unique_ptr<AlphaMovie> AlphaMovie::open(const std::filesystem::path& file, std::string& error) {
    std::unique_ptr<AlphaMovie> movie(new AlphaMovie());
    movie->state_ = std::make_unique<State>();
    movie->state_->file = file;
    if (std::string why = movie->rewind(); !why.empty()) {
        error = pathToUtf8(file.filename()) + ": " + why;
        return nullptr;
    }
    return movie;
}

std::string AlphaMovie::rewind() {
    // Starting again is opening again: some formats (GIF) cannot seek, and logos are short.
    const std::filesystem::path file = state_->file;
    state_ = std::make_unique<State>();
    State& s = *state_;
    s.file = file;
    shownTime_ = -1.0;
    AVFormatContext* raw = nullptr;
    int code = avformat_open_input(&raw, urlFor(file).c_str(), nullptr, nullptr);
    if (code < 0) return "cannot open: " + errorText(code);
    s.format.reset(raw);
    if (code = avformat_find_stream_info(raw, nullptr); code < 0) return "not a readable video: " + errorText(code);
    s.index = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (s.index < 0) return "no picture in the file";
    s.stream = raw->streams[s.index];
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        if (static_cast<int>(i) != s.index) raw->streams[i]->discard = AVDISCARD_ALL;
    }
    std::string error;
    s.picture = openDecoder(s.stream->codecpar, error);
    if (!s.picture) return error;
    // A WebM with transparency says so, and carries the alpha as a second VP8 or VP9 picture.
    const AVDictionaryEntry* mode = av_dict_get(s.stream->metadata, "alpha_mode", nullptr, 0);
    const AVCodecID id = s.stream->codecpar->codec_id;
    if (mode && std::strcmp(mode->value, "1") == 0 && (id == AV_CODEC_ID_VP8 || id == AV_CODEC_ID_VP9)) {
        s.alpha = openDecoder(s.stream->codecpar, error);
        if (!s.alpha) return "cannot decode the transparency: " + error;
    }
    s.packet.reset(av_packet_alloc());
    s.alphaPacket.reset(av_packet_alloc());
    if (!s.packet || !s.alphaPacket) return "out of memory";

    const auto format = static_cast<AVPixelFormat>(s.stream->codecpar->format);
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
    const bool rgb = descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL));
    alpha_ = s.alpha || (descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_PAL)));
    const AVColorSpace space = s.stream->codecpar->color_space;
    s.color.matrix = rgb ? ColorMatrix::RGB
                         : (space == AVCOL_SPC_BT470BG || space == AVCOL_SPC_SMPTE170M) ? ColorMatrix::BT601
                         : space == AVCOL_SPC_BT2020_NCL                                 ? ColorMatrix::BT2020
                                                                                          : ColorMatrix::BT709;
    s.color.range = rgb || s.stream->codecpar->color_range == AVCOL_RANGE_JPEG ? ColorRange::Full : ColorRange::Limited;

    if (!decodeNext()) return "no picture could be decoded";
    s.shown = std::move(s.next);
    s.shownAlpha = std::move(s.nextAlpha);
    s.haveNext = false;
    shownTime_ = 0.0;
    width_ = s.shown->width;
    height_ = s.shown->height;
    if (width_ <= 0 || height_ <= 0) return "the picture has no size";
    double length = 0.0;
    if (s.stream->duration > 0) {
        length = static_cast<double>(s.stream->duration) * av_q2d(s.stream->time_base);
    } else if (raw->duration > 0) {
        length = static_cast<double>(raw->duration) / AV_TIME_BASE;
    }
    seconds_ = std::max(length, 0.0);
    return {};
}

bool AlphaMovie::decodeNext() {
    State& s = *state_;
    while (true) {
        if (!s.pictures.empty()) {
            FramePtr picture = std::move(s.pictures.front());
            s.pictures.pop_front();
            const std::int64_t stamp = frameStamp(picture.get());
            if (s.origin == kNoTime) s.origin = stamp;
            // The alpha picture made from the same packet carries the same time.
            FramePtr alpha;
            while (!s.alphas.empty()) {
                const std::int64_t at = frameStamp(s.alphas.front().get());
                if (at != kNoTime && stamp != kNoTime && at > stamp) break;
                FramePtr candidate = std::move(s.alphas.front());
                s.alphas.pop_front();
                if (at == stamp) {
                    alpha = std::move(candidate);
                    break;
                }
            }
            s.next = std::move(picture);
            s.nextAlpha = std::move(alpha);
            s.nextTime = s.secondsOf(stamp);
            s.haveNext = true;
            return true;
        }
        if (s.sentEnd) return false;
        const int code = av_read_frame(s.format.get(), s.packet.get());
        if (code < 0) {
            avcodec_send_packet(s.picture.get(), nullptr);
            receiveAll(s.picture.get(), s.pictures);
            if (s.alpha) {
                avcodec_send_packet(s.alpha.get(), nullptr);
                receiveAll(s.alpha.get(), s.alphas);
            }
            s.sentEnd = true;
            continue;
        }
        if (s.packet->stream_index == s.index) {
            if (s.alpha) {
                std::size_t size = 0;
                const std::uint8_t* extra = av_packet_get_side_data(s.packet.get(), AV_PKT_DATA_MATROSKA_BLOCKADDITIONAL, &size);
                // Eight bytes of BlockAddID (1 for alpha), then the alpha picture's own packet.
                if (extra && size > 8 && extra[7] == 1 && std::all_of(extra, extra + 7, [](std::uint8_t b) { return b == 0; })) {
                    av_packet_unref(s.alphaPacket.get());
                    if (av_new_packet(s.alphaPacket.get(), static_cast<int>(size - 8)) == 0) {
                        std::memcpy(s.alphaPacket->data, extra + 8, size - 8);
                        s.alphaPacket->pts = s.packet->pts;
                        s.alphaPacket->dts = s.packet->dts;
                        s.alphaPacket->flags = s.packet->flags;
                        if (avcodec_send_packet(s.alpha.get(), s.alphaPacket.get()) == 0) receiveAll(s.alpha.get(), s.alphas);
                    }
                }
            }
            if (avcodec_send_packet(s.picture.get(), s.packet.get()) == 0) receiveAll(s.picture.get(), s.pictures);
        }
        av_packet_unref(s.packet.get());
    }
}

std::string AlphaMovie::frameAt(double seconds, Image& out) {
    seconds = std::max(seconds, 0.0);
    if (seconds + 1e-6 < shownTime_) {
        if (std::string error = rewind(); !error.empty()) return error;
    }
    State& s = *state_;
    while (true) {
        if (!s.haveNext && !decodeNext()) break;
        if (s.nextTime > seconds + 1e-6) break;
        s.shown = std::move(s.next);
        s.shownAlpha = std::move(s.nextAlpha);
        s.haveNext = false;
        shownTime_ = s.nextTime;
    }
    if (out.width == width_ && out.height == height_ && s.convertedTime == shownTime_) return {};
    if (std::string error = convert(out); !error.empty()) return error;
    s.convertedTime = shownTime_;
    return {};
}

std::string AlphaMovie::convert(Image& out) {
    State& s = *state_;
    if (out.width != width_ || out.height != height_) out = Image(width_, height_);
    if (std::string error = s.converter.convert(s.shown.get(), s.color, ScaleFilter::Smooth, out, 0, 0, width_, height_); !error.empty()) {
        return error;
    }
    if (s.alpha) {
        // The alpha picture's brightness is the transparency (full range, as it was encoded).
        const AVFrame* alpha = s.shownAlpha.get();
        for (int y = 0; y < height_; ++y) {
            std::uint8_t* p = out.row(y);
            if (!alpha) {
                for (int x = 0; x < width_; ++x) p[x * 4 + 3] = 255;
                continue;
            }
            const int ay = std::min(alpha->height - 1, y * alpha->height / height_);
            const std::uint8_t* line = alpha->data[0] + static_cast<std::ptrdiff_t>(ay) * alpha->linesize[0];
            for (int x = 0; x < width_; ++x) p[x * 4 + 3] = line[std::min(alpha->width - 1, x * alpha->width / width_)];
        }
    }
    return {};
}

Image movieStill(const std::filesystem::path& file, std::string& error) {
    std::unique_ptr<AlphaMovie> movie = AlphaMovie::open(file, error);
    if (!movie) return {};
    Image image;
    // Far past the end: the last frame, where an animated logo has settled.
    if (std::string why = movie->frameAt(1e9, image); !why.empty()) {
        error = pathToUtf8(file.filename()) + ": " + why;
        return {};
    }
    return image;
}

}  // namespace tbr::media
