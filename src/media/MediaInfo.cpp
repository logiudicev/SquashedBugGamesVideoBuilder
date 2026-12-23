#include "media/MediaInfo.hpp"

#include "core/PathText.hpp"
#include "media/FFmpeg.hpp"

#include <cmath>
#include <format>

namespace tbr::media {

const char* name(ColorMatrix matrix) {
    switch (matrix) {
        case ColorMatrix::BT709: return "BT.709";
        case ColorMatrix::BT601: return "BT.601";
        case ColorMatrix::BT2020: return "BT.2020";
        case ColorMatrix::RGB: return "RGB";
    }
    return "?";
}

const char* name(ColorRange range) { return range == ColorRange::Full ? "full" : "limited"; }

ColorMatrix guessMatrix(int height) { return height >= 720 ? ColorMatrix::BT709 : ColorMatrix::BT601; }

namespace {

Rate toRate(AVRational r) {
    if (r.num <= 0 || r.den <= 0) return Rate{0, 1};
    return Rate{r.num, r.den}.reduced();
}

int rotationOf(const AVCodecParameters* parameters) {
    const AVPacketSideData* side = av_packet_side_data_get(parameters->coded_side_data,
                                                           parameters->nb_coded_side_data,
                                                           AV_PKT_DATA_DISPLAYMATRIX);
    if (!side || side->size < 9 * sizeof(std::int32_t)) return 0;
    // The matrix describes a counter-clockwise rotation; report clockwise.
    const double angle = -av_display_rotation_get(reinterpret_cast<const std::int32_t*>(side->data));
    if (std::isnan(angle)) return 0;
    int degrees = static_cast<int>(std::lround(angle / 90.0)) * 90 % 360;
    if (degrees < 0) degrees += 360;
    return degrees;
}

VideoStreamInfo describeVideo(AVFormatContext* format, AVStream* stream) {
    const AVCodecParameters* p = stream->codecpar;
    VideoStreamInfo v;
    v.streamIndex = stream->index;
    v.codec = avcodec_get_name(p->codec_id);
    const auto pixelFormat = static_cast<AVPixelFormat>(p->format);
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(pixelFormat);
    v.pixelFormat = descriptor ? descriptor->name : "unknown";
    v.width = p->width;
    v.height = p->height;
    v.rotationDegrees = rotationOf(p);
    v.averageRate = toRate(stream->avg_frame_rate);
    // r_frame_rate is the lowest rate that can represent every timestamp. For
    // constant-rate files it equals the average; for captures with uneven
    // timestamps it is far higher.
    v.nominalRate = toRate(stream->r_frame_rate);
    if (!v.nominalRate.valid()) v.nominalRate = toRate(av_guess_frame_rate(format, stream, nullptr));
    if (!v.averageRate.valid()) v.averageRate = v.nominalRate;
    if (v.averageRate.valid() && v.nominalRate.valid()) {
        const double a = v.averageRate.perSecond(), n = v.nominalRate.perSecond();
        v.variableFrameRate = std::fabs(a - n) > 0.005 * n;
    }
    v.frameCount = stream->nb_frames;
    if (stream->duration != AV_NOPTS_VALUE) v.duration = toTime(stream->duration, stream->time_base);

    const bool rgb = descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_RGB);
    v.hasAlpha = descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA);
    if (rgb) {
        v.matrix = ColorMatrix::RGB;
        v.range = ColorRange::Full;
    } else {
        switch (p->color_space) {
            case AVCOL_SPC_BT709: v.matrix = ColorMatrix::BT709; break;
            case AVCOL_SPC_BT470BG:
            case AVCOL_SPC_SMPTE170M:
            case AVCOL_SPC_SMPTE240M: v.matrix = ColorMatrix::BT601; break;
            case AVCOL_SPC_BT2020_NCL:
            case AVCOL_SPC_BT2020_CL: v.matrix = ColorMatrix::BT2020; break;
            default:
                v.matrix = guessMatrix(p->height);
                v.matrixGuessed = true;
        }
        const bool fullRangeFormat = pixelFormat == AV_PIX_FMT_YUVJ420P || pixelFormat == AV_PIX_FMT_YUVJ422P ||
                                     pixelFormat == AV_PIX_FMT_YUVJ444P;
        if (p->color_range == AVCOL_RANGE_JPEG || fullRangeFormat) {
            v.range = ColorRange::Full;
        } else {
            v.range = ColorRange::Limited;
            v.rangeGuessed = p->color_range == AVCOL_RANGE_UNSPECIFIED;
        }
    }
    v.hdr = p->color_trc == AVCOL_TRC_SMPTE2084 || p->color_trc == AVCOL_TRC_ARIB_STD_B67;
    v.interlaced = p->field_order != AV_FIELD_PROGRESSIVE && p->field_order != AV_FIELD_UNKNOWN;
    return v;
}

}  // namespace

ProbeResult probe(const std::filesystem::path& file) {
    ProbeResult result;
    AVFormatContext* raw = nullptr;
    int code = avformat_open_input(&raw, urlFor(file).c_str(), nullptr, nullptr);
    if (code < 0) {
        result.error = "cannot open " + pathToUtf8(file) + ": " + errorText(code);
        return result;
    }
    FormatInputPtr format(raw);
    code = avformat_find_stream_info(format.get(), nullptr);
    if (code < 0) {
        result.error = pathToUtf8(file) + ": cannot read stream information: " + errorText(code);
        return result;
    }

    MediaInfo info;
    info.file = file;
    info.container = format->iformat ? format->iformat->name : "";

    const int videoIndex = av_find_best_stream(format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audioIndex = av_find_best_stream(format.get(), AVMEDIA_TYPE_AUDIO, -1, videoIndex, nullptr, 0);
    if (videoIndex < 0 && audioIndex < 0) {
        result.error = pathToUtf8(file) + ": no video or audio stream found";
        return result;
    }

    Time videoStart{}, audioStart{};
    if (videoIndex >= 0) {
        AVStream* stream = format->streams[videoIndex];
        // Cover art in a music file is a "video" stream with one picture; skip it.
        if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0) {
            info.video = describeVideo(format.get(), stream);
            if (stream->start_time != AV_NOPTS_VALUE) videoStart = toTime(stream->start_time, stream->time_base);
        }
    }
    if (audioIndex >= 0) {
        AVStream* stream = format->streams[audioIndex];
        AudioStreamInfo a;
        a.streamIndex = audioIndex;
        a.codec = avcodec_get_name(stream->codecpar->codec_id);
        a.sampleRate = stream->codecpar->sample_rate;
        a.channels = stream->codecpar->ch_layout.nb_channels;
        if (stream->duration != AV_NOPTS_VALUE) a.duration = toTime(stream->duration, stream->time_base);
        if (stream->start_time != AV_NOPTS_VALUE) audioStart = toTime(stream->start_time, stream->time_base);
        info.audio = a;
    }
    if (!info.video && !info.audio) {
        result.error = pathToUtf8(file) + ": no usable video or audio stream found";
        return result;
    }

    info.origin = info.video ? videoStart : audioStart;
    Time end{};
    if (info.video) end = std::max(end, videoStart + info.video->duration - info.origin);
    if (info.audio) end = std::max(end, audioStart + info.audio->duration - info.origin);
    // A stream that does not say how long it is (Matroska, WebM) has the
    // container's length. Without this, sound that starts a moment after the
    // picture would make that moment the length of the whole file.
    const bool unknown = (info.video && info.video->duration <= Time{}) || (info.audio && info.audio->duration <= Time{});
    if ((end <= Time{} || unknown) && format->duration != AV_NOPTS_VALUE) end = std::max(end, toTime(format->duration, AV_TIME_BASE_Q));
    info.duration = end;
    // Streams without their own duration (Matroska) inherit the container's.
    if (info.video && info.video->duration <= Time{}) info.video->duration = end;
    if (info.audio && info.audio->duration <= Time{}) info.audio->duration = end;

    result.info = std::move(info);
    return result;
}

std::string MediaInfo::describe() const {
    std::string text = std::format("{}\n  container: {}\n  duration:  {:.3f} s\n", pathToUtf8(file), container,
                                   duration.seconds());
    if (video) {
        const VideoStreamInfo& v = *video;
        text += std::format("  video:     {} {}x{} {} {:.3f} fps{}\n", v.codec, v.width, v.height, v.pixelFormat,
                            v.averageRate.perSecond(),
                            v.variableFrameRate ? std::format(" (variable; container says {:.3f})",
                                                              v.nominalRate.perSecond())
                                                : std::string{});
        text += std::format("  color:    {}{}, {} range{}{}\n", name(v.matrix), v.matrixGuessed ? " (assumed)" : "",
                            name(v.range), v.rangeGuessed ? " (assumed)" : "", v.hdr ? ", HDR" : "");
        if (v.rotationDegrees != 0) text += std::format("  rotation:  {} degrees\n", v.rotationDegrees);
        if (v.interlaced) text += "  interlaced\n";
    }
    if (audio) {
        text += std::format("  audio:     {} {} Hz, {} channel{}\n", audio->codec, audio->sampleRate, audio->channels,
                            audio->channels == 1 ? "" : "s");
    }
    return text;
}

}  // namespace tbr::media
