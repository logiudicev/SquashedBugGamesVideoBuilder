#include "media/ImageFile.hpp"

#include "core/PathText.hpp"
#include "media/AlphaMovie.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace tbr::media {

Image loadImage(const std::filesystem::path& file, std::string& error) {
    // An animated logo stands still as its last frame, where it has settled.
    if (isMovieFile(file)) return movieStill(file, error);
    const std::string name = pathToUtf8(file);
    AVFormatContext* raw = nullptr;
    int code = avformat_open_input(&raw, urlFor(file).c_str(), nullptr, nullptr);
    if (code < 0) {
        error = "cannot open " + name + ": " + errorText(code);
        return {};
    }
    FormatInputPtr format(raw);
    if (code = avformat_find_stream_info(raw, nullptr); code < 0) {
        error = name + ": not a readable picture: " + errorText(code);
        return {};
    }
    const int index = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (index < 0) {
        error = name + ": not a picture";
        return {};
    }
    AVStream* stream = raw->streams[index];
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) {
        error = name + ": no decoder for this picture format in this build";
        return {};
    }
    CodecContextPtr codec(avcodec_alloc_context3(decoder));
    avcodec_parameters_to_context(codec.get(), stream->codecpar);
    if (code = avcodec_open2(codec.get(), decoder, nullptr); code < 0) {
        error = name + ": cannot decode: " + errorText(code);
        return {};
    }
    PacketPtr packet(av_packet_alloc());
    FramePtr frame(av_frame_alloc());
    bool got = false, sentEnd = false;
    while (!got) {
        code = avcodec_receive_frame(codec.get(), frame.get());
        if (code == 0) {
            got = true;
            break;
        }
        if (code != AVERROR(EAGAIN) || sentEnd) break;
        code = av_read_frame(raw, packet.get());
        if (code < 0) {
            avcodec_send_packet(codec.get(), nullptr);
            sentEnd = true;
            continue;
        }
        if (packet->stream_index == index) avcodec_send_packet(codec.get(), packet.get());
        av_packet_unref(packet.get());
    }
    if (!got || frame->width <= 0 || frame->height <= 0) {
        error = name + ": the picture could not be decoded";
        return {};
    }

    // Stills are full-range: PNG and WebP are RGB, JPEG is full-range BT.601.
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
    const bool rgb = descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_RGB);
    ColorInterpretation color{rgb ? ColorMatrix::RGB : ColorMatrix::BT601, ColorRange::Full};
    Image image(frame->width, frame->height);
    FrameConverter converter;
    error = converter.convert(frame.get(), color, ScaleFilter::Smooth, image, 0, 0, frame->width, frame->height);
    if (!error.empty()) {
        error = name + ": " + error;
        return {};
    }
    if (!descriptor || !(descriptor->flags & AV_PIX_FMT_FLAG_ALPHA)) {
        for (std::size_t i = 3; i < image.pixels.size(); i += 4) image.pixels[i] = 255;
    }
    return image;
}

namespace {

/// Encodes the filled frame and writes it, to a temporary name first.
std::string writeEncoded(AVCodecContext* codec, AVFrame* frame, const char* what, const std::filesystem::path& file) {
    PacketPtr packet(av_packet_alloc());
    int code = avcodec_send_frame(codec, frame);
    if (code >= 0) code = avcodec_send_frame(codec, nullptr);
    if (code >= 0) code = avcodec_receive_packet(codec, packet.get());
    if (code < 0) return std::string(what) + " encoding failed: " + errorText(code);

    std::filesystem::path temp = file;
    temp += ".part";
#ifdef _WIN32
    std::FILE* out = _wfopen(temp.c_str(), L"wb");
#else
    std::FILE* out = std::fopen(temp.c_str(), "wb");
#endif
    if (!out) return "cannot write " + pathToUtf8(temp);
    const bool ok = std::fwrite(packet->data, 1, static_cast<std::size_t>(packet->size), out) ==
                    static_cast<std::size_t>(packet->size);
    const bool closed = std::fclose(out) == 0;
    std::error_code ec;
    if (!ok || !closed) {
        std::filesystem::remove(temp, ec);
        return "cannot write " + pathToUtf8(temp) + " (is the disk full?)";
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return "cannot write " + pathToUtf8(file);
    }
    return {};
}

}  // namespace

std::string savePng(const Image& image, const std::filesystem::path& file) {
    if (image.empty()) return "internal error: empty picture";
    const AVCodec* encoder = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!encoder) return "this build has no PNG encoder";
    CodecContextPtr codec(avcodec_alloc_context3(encoder));
    codec->width = image.width;
    codec->height = image.height;
    codec->pix_fmt = AV_PIX_FMT_RGBA;
    codec->time_base = AVRational{1, 1};
    int code = avcodec_open2(codec.get(), encoder, nullptr);
    if (code < 0) return "cannot start the PNG encoder: " + errorText(code);

    FramePtr frame(av_frame_alloc());
    frame->format = AV_PIX_FMT_RGBA;
    frame->width = image.width;
    frame->height = image.height;
    if (code = av_frame_get_buffer(frame.get(), 0); code < 0) return "out of memory";
    for (int y = 0; y < image.height; ++y) {
        std::memcpy(frame->data[0] + static_cast<std::ptrdiff_t>(y) * frame->linesize[0], image.row(y),
                    static_cast<std::size_t>(image.width) * 4);
    }
    return writeEncoded(codec.get(), frame.get(), "PNG", file);
}

std::string saveJpeg(const Image& image, const std::filesystem::path& file) {
    if (image.empty()) return "internal error: empty picture";
    const AVCodec* encoder = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!encoder) return "this build has no JPEG encoder";
    CodecContextPtr codec(avcodec_alloc_context3(encoder));
    codec->width = image.width;
    codec->height = image.height;
    codec->pix_fmt = AV_PIX_FMT_YUV444P;  // full color detail: red letters keep their edges
    codec->color_range = AVCOL_RANGE_JPEG;
    codec->time_base = AVRational{1, 1};
    codec->flags |= AV_CODEC_FLAG_QSCALE;
    codec->global_quality = 3 * FF_QP2LAMBDA;
    codec->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
    if (const int code = avcodec_open2(codec.get(), encoder, nullptr); code < 0) return "cannot start the JPEG encoder: " + errorText(code);

    FramePtr frame(av_frame_alloc());
    frame->format = AV_PIX_FMT_YUV444P;
    frame->color_range = AVCOL_RANGE_JPEG;
    frame->width = image.width;
    frame->height = image.height;
    frame->quality = codec->global_quality;
    if (av_frame_get_buffer(frame.get(), 0) < 0) return "out of memory";
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
    for (int y = 0; y < image.height; ++y) {
        const std::uint8_t* from = image.row(y);
        std::uint8_t* to[3];
        for (int plane = 0; plane < 3; ++plane) to[plane] = frame->data[plane] + static_cast<std::ptrdiff_t>(y) * frame->linesize[plane];
        for (int x = 0; x < image.width; ++x, from += 4) {
            const float r = from[0], g = from[1], b = from[2];
            to[0][x] = byte(0.299f * r + 0.587f * g + 0.114f * b);
            to[1][x] = byte(128.0f - 0.168736f * r - 0.331264f * g + 0.5f * b);
            to[2][x] = byte(128.0f + 0.5f * r - 0.418688f * g - 0.081312f * b);
        }
    }
    return writeEncoded(codec.get(), frame.get(), "JPEG", file);
}

}  // namespace tbr::media
