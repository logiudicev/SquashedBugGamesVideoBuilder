#include "media/MovieWriter.hpp"

#include "core/PathText.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>

namespace tbr::media {
namespace {

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChunk = 1024;

const AVCodec* pickH264Encoder(const std::string& forced) {
    if (!forced.empty()) return avcodec_find_encoder_by_name(forced.c_str());
    // Software first: best quality per bit and reproducible. Hardware
    // encoders that need GPU-side frames (VAAPI) are not usable from here.
    for (const char* name : {"libx264", "h264_videotoolbox", "h264_nvenc", "h264_amf"}) {
        if (const AVCodec* codec = avcodec_find_encoder_by_name(name)) return codec;
    }
    return nullptr;
}

void set(AVCodecContext* codec, const char* key, const char* value) {
    av_opt_set(codec->priv_data, key, value, 0);
}

std::string sizeText(std::int64_t bytes) {
    char text[32];
    const double gb = static_cast<double>(bytes) / 1e9;
    if (gb < 1.0) {
        std::snprintf(text, sizeof text, "%.0f MB", static_cast<double>(bytes) / 1e6);
    } else {
        std::snprintf(text, sizeof text, gb < 10.0 ? "%.1f GB" : "%.0f GB", gb);
    }
    return text;
}

}  // namespace

std::int64_t estimatedMovieBytes(const MovieSettings& settings, double seconds) {
    if (seconds <= 0.0) return 0;
    const double pixelsPerSecond =
        static_cast<double>(settings.width) * settings.height * settings.frameRate.perSecond();
    double videoBits = 0.0;
    if (settings.format == MovieFormat::ProResMov) {
        // ProRes 422 HQ is nominally 220 Mbit/s for 1080p at 29.97 frames per
        // second (3.5 bits per pixel); grainy pictures measure up to about 4.2.
        videoBits = pixelsPerSecond * 4.3;
    } else {
        // Constant-quality H.264 depends on the picture. Fast gameplay at the
        // master quality stays under about 0.3 bits per pixel (37 Mbit/s for
        // 1080p60); a peak bit rate caps it.
        videoBits = pixelsPerSecond * 0.3;
        if (settings.maxBitRate > 0) videoBits = std::min(videoBits, static_cast<double>(settings.maxBitRate));
    }
    // 24-bit stereo PCM at 48 kHz in a MOV, 320 kbit/s AAC in an MP4.
    const double audioBits = !settings.audio ? 0.0
                             : settings.format == MovieFormat::ProResMov ? 48000.0 * 2 * 24
                                                                         : 320000.0;
    // A few percent for the container, and a megabyte for the index and headers.
    return static_cast<std::int64_t>((videoBits + audioBits) / 8.0 * seconds * 1.03) + 1'000'000;
}

void MovieWriter::fail(const std::string& what, int code) {
    if (error_.empty()) error_ = pathToUtf8(finalFile_) + ": " + what + (code != 0 ? ": " + errorText(code) : "");
}

std::unique_ptr<MovieWriter> MovieWriter::create(const std::filesystem::path& file, const MovieSettings& settings,
                                                 std::string& error) {
    if (settings.width <= 0 || settings.height <= 0 || settings.width % 2 != 0 || settings.height % 2 != 0) {
        error = "the output size must be even and positive";
        return nullptr;
    }
    if (!settings.frameRate.exact()) {
        error = "the output frame rate cannot be represented exactly";
        return nullptr;
    }
    if (settings.expectedSeconds > 0.0) {
        std::filesystem::path folder = file.parent_path();
        if (folder.empty()) folder = ".";
        std::error_code ec;
        const std::filesystem::space_info space = std::filesystem::space(folder, ec);
        const std::int64_t needed = estimatedMovieBytes(settings, settings.expectedSeconds);
        // A disk that cannot be asked is not a reason to refuse.
        if (!ec && space.available < static_cast<std::uintmax_t>(needed)) {
            error = "not enough free disk space in " + pathToUtf8(folder) + ": this export needs up to about " +
                    sizeText(needed) + " and " + sizeText(static_cast<std::int64_t>(space.available)) +
                    " is free. Free some space or export to another drive";
            return nullptr;
        }
    }
    std::unique_ptr<MovieWriter> writer(new MovieWriter());
    writer->settings_ = settings;
    writer->finalFile_ = file;
    writer->partFile_ = file;
    writer->partFile_ += ".part";

    const char* muxer = settings.format == MovieFormat::ProResMov ? "mov" : "mp4";
    int code = avformat_alloc_output_context2(&writer->format_, nullptr, muxer, urlFor(writer->partFile_).c_str());
    if (code < 0 || !writer->format_) {
        error = "cannot create the " + std::string(muxer) + " writer: " + errorText(code);
        return nullptr;
    }
    if (!writer->openVideo(error)) return nullptr;
    if (settings.audio && !writer->openAudio(error)) return nullptr;

    code = avio_open(&writer->format_->pb, urlFor(writer->partFile_).c_str(), AVIO_FLAG_WRITE);
    if (code < 0) {
        error = "cannot write " + pathToUtf8(writer->partFile_) + ": " + errorText(code);
        return nullptr;
    }
    AVDictionary* options = nullptr;
    // Put the index at the front so playback can start before the download ends.
    av_dict_set(&options, "movflags", "+faststart", 0);
    code = avformat_write_header(writer->format_, &options);
    av_dict_free(&options);
    if (code < 0) {
        error = "cannot start " + pathToUtf8(writer->partFile_) + ": " + errorText(code);
        return nullptr;
    }
    writer->headerWritten_ = true;
    writer->packet_.reset(av_packet_alloc());
    return writer;
}

bool MovieWriter::openVideo(std::string& error) {
    const bool prores = settings_.format == MovieFormat::ProResMov;
    const AVCodec* encoder = prores ? avcodec_find_encoder_by_name("prores_ks") : pickH264Encoder(settings_.encoderName);
    if (!encoder) {
        error = prores ? "this build has no ProRes encoder"
                       : (settings_.encoderName.empty()
                              ? "this build has no H.264 encoder; enable the x264 feature or a hardware encoder"
                              : "this build has no encoder named " + settings_.encoderName);
        return false;
    }
    videoEncoderName_ = encoder->name;
    video_.reset(avcodec_alloc_context3(encoder));
    AVCodecContext* c = video_.get();
    c->width = settings_.width;
    c->height = settings_.height;
    c->time_base = AVRational{static_cast<int>(settings_.frameRate.den), static_cast<int>(settings_.frameRate.num)};
    c->framerate = AVRational{static_cast<int>(settings_.frameRate.num), static_cast<int>(settings_.frameRate.den)};
    c->sample_aspect_ratio = AVRational{1, 1};
    c->colorspace = AVCOL_SPC_BT709;
    c->color_primaries = AVCOL_PRI_BT709;
    c->color_trc = AVCOL_TRC_BT709;
    c->color_range = AVCOL_RANGE_MPEG;
    c->chroma_sample_location = AVCHROMA_LOC_LEFT;
    c->thread_count = 0;

    const double fps = settings_.frameRate.perSecond();
    const bool master = settings_.speed == EncodeSpeed::Master;
    const int quality = settings_.quality > 0 ? settings_.quality : (master ? 15 : 20);
    const std::string name = encoder->name;

    if (prores) {
        c->pix_fmt = AV_PIX_FMT_YUV422P10LE;
        set(c, "profile", "hq");
        set(c, "vendor", "apl0");
    } else {
        c->pix_fmt = AV_PIX_FMT_YUV420P;
        c->profile = AV_PROFILE_H264_HIGH;
        // What the upload guidelines of the large platforms ask for: a closed
        // group of pictures half a second long with two B-frames.
        c->gop_size = std::max(1, static_cast<int>(std::lround(fps / 2.0)));
        c->max_b_frames = 2;
        if (settings_.maxBitRate > 0) {
            c->rc_max_rate = settings_.maxBitRate;
            c->rc_buffer_size = static_cast<int>(std::min<std::int64_t>(settings_.maxBitRate * 2, INT32_MAX));
        }
        // Used by encoders without a constant-quality mode: about 0.1 bit per
        // pixel per frame, which is 50 Mb/s for 4K at 60 fps.
        const auto fallbackRate = static_cast<std::int64_t>(
            static_cast<double>(settings_.width) * settings_.height * fps * (master ? 0.10 : 0.06));
        if (name == "libx264") {
            set(c, "preset", master ? "slow" : "veryfast");
            set(c, "crf", std::to_string(quality).c_str());
            set(c, "x264-params", "open-gop=0");
        } else if (name == "h264_nvenc") {
            set(c, "preset", master ? "p7" : "p4");
            set(c, "tune", "hq");
            set(c, "rc", "vbr");
            set(c, "cq", std::to_string(quality + 3).c_str());
            c->bit_rate = 0;
        } else {
            c->bit_rate = settings_.maxBitRate > 0 ? std::min(fallbackRate, settings_.maxBitRate) : fallbackRate;
        }
    }
    if (format_->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (const int code = avcodec_open2(c, encoder, nullptr); code < 0) {
        error = "cannot start the " + name + " encoder: " + errorText(code);
        return false;
    }
    videoStream_ = avformat_new_stream(format_, nullptr);
    avcodec_parameters_from_context(videoStream_->codecpar, c);
    videoStream_->time_base = c->time_base;
    videoStream_->avg_frame_rate = c->framerate;
    videoStream_->r_frame_rate = c->framerate;

    scaler_.reset(sws_alloc_context());
    scaler_->flags = SWS_LANCZOS | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;
    scaler_->threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    rgb_.reset(av_frame_alloc());
    rgb_->format = AV_PIX_FMT_RGBA;
    rgb_->width = settings_.width;
    rgb_->height = settings_.height;
    rgb_->colorspace = AVCOL_SPC_RGB;
    rgb_->color_range = AVCOL_RANGE_JPEG;
    rgb_->color_primaries = AVCOL_PRI_BT709;
    rgb_->color_trc = AVCOL_TRC_BT709;
    if (const int code = av_frame_get_buffer(rgb_.get(), 0); code < 0) {
        error = "out of memory: " + errorText(code);
        return false;
    }
    return true;
}

bool MovieWriter::openAudio(std::string& error) {
    const bool pcm = settings_.format == MovieFormat::ProResMov;
    const AVCodec* encoder = avcodec_find_encoder(pcm ? AV_CODEC_ID_PCM_S24LE : AV_CODEC_ID_AAC);
    if (!encoder) {
        error = "this build has no audio encoder for the chosen format";
        return false;
    }
    audio_.reset(avcodec_alloc_context3(encoder));
    AVCodecContext* c = audio_.get();
    c->sample_rate = kAudioSampleRate;
    c->sample_fmt = pcm ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLTP;
    c->ch_layout = AV_CHANNEL_LAYOUT_STEREO;
    c->time_base = AVRational{1, kAudioSampleRate};
    if (!pcm) c->bit_rate = 320000;
    if (format_->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (const int code = avcodec_open2(c, encoder, nullptr); code < 0) {
        error = std::string("cannot start the ") + encoder->name + " audio encoder: " + errorText(code);
        return false;
    }
    audioStream_ = avformat_new_stream(format_, nullptr);
    avcodec_parameters_from_context(audioStream_->codecpar, c);
    audioStream_->time_base = c->time_base;
    return true;
}

bool MovieWriter::encode(AVCodecContext* codec, AVStream* stream, AVFrame* frame) {
    int code = avcodec_send_frame(codec, frame);
    if (code < 0) {
        fail("encoding failed", code);
        return false;
    }
    for (;;) {
        code = avcodec_receive_packet(codec, packet_.get());
        if (code == AVERROR(EAGAIN) || code == AVERROR_EOF) return true;
        if (code < 0) {
            fail("encoding failed", code);
            return false;
        }
        av_packet_rescale_ts(packet_.get(), codec->time_base, stream->time_base);
        packet_->stream_index = stream->index;
        code = av_interleaved_write_frame(format_, packet_.get());
        av_packet_unref(packet_.get());
        if (code < 0) {
            fail("writing failed (is the disk full?)", code);
            return false;
        }
    }
}

bool MovieWriter::writeVideo(const Image& image, std::int64_t frameIndex) {
    if (!error_.empty() || finished_) return false;
    if (image.width != settings_.width || image.height != settings_.height) {
        fail("internal error: picture size does not match the output", 0);
        return false;
    }
    if (frameIndex < 0) frameIndex = nextVideoIndex_;
    if (frameIndex < nextVideoIndex_) {
        fail("internal error: frames must be written in order", 0);
        return false;
    }
    if (av_frame_make_writable(rgb_.get()) < 0) {
        fail("out of memory", 0);
        return false;
    }
    for (int y = 0; y < image.height; ++y) {
        std::memcpy(rgb_->data[0] + static_cast<std::ptrdiff_t>(y) * rgb_->linesize[0], image.row(y),
                    static_cast<std::size_t>(image.width) * 4);
    }
    FramePtr yuv(av_frame_alloc());
    yuv->format = video_->pix_fmt;
    yuv->width = settings_.width;
    yuv->height = settings_.height;
    yuv->colorspace = AVCOL_SPC_BT709;
    yuv->color_range = AVCOL_RANGE_MPEG;
    yuv->color_primaries = AVCOL_PRI_BT709;
    yuv->color_trc = AVCOL_TRC_BT709;
    yuv->chroma_location = AVCHROMA_LOC_LEFT;
    int code = av_frame_get_buffer(yuv.get(), 0);
    if (code >= 0) code = sws_scale_frame(scaler_.get(), yuv.get(), rgb_.get());
    if (code < 0) {
        fail("cannot convert the picture for encoding", code);
        return false;
    }
    yuv->pts = frameIndex;
    yuv->duration = 1;
    if (!encode(video_.get(), videoStream_, yuv.get())) return false;
    nextVideoIndex_ = frameIndex + 1;
    ++videoFrames_;
    return true;
}

bool MovieWriter::flushAudio(bool final) {
    const std::size_t chunkValues = static_cast<std::size_t>(kAudioChunk) * 2;
    std::size_t offset = 0;
    while (audioPending_.size() - offset >= chunkValues || (final && audioPending_.size() > offset)) {
        const int frames = static_cast<int>(std::min<std::size_t>(kAudioChunk, (audioPending_.size() - offset) / 2));
        FramePtr frame(av_frame_alloc());
        frame->format = audio_->sample_fmt;
        frame->sample_rate = kAudioSampleRate;
        frame->nb_samples = frames;
        av_channel_layout_copy(&frame->ch_layout, &audio_->ch_layout);
        if (const int code = av_frame_get_buffer(frame.get(), 0); code < 0) {
            fail("out of memory", code);
            return false;
        }
        const float* in = audioPending_.data() + offset;
        if (audio_->sample_fmt == AV_SAMPLE_FMT_FLTP) {
            auto* left = reinterpret_cast<float*>(frame->data[0]);
            auto* right = reinterpret_cast<float*>(frame->data[1]);
            for (int i = 0; i < frames; ++i) {
                left[i] = in[i * 2];
                right[i] = in[i * 2 + 1];
            }
        } else {
            auto* out = reinterpret_cast<std::int32_t*>(frame->data[0]);
            for (int i = 0; i < frames * 2; ++i) {
                const double scaled = std::clamp(static_cast<double>(in[i]), -1.0, 1.0) * 2147483647.0;
                out[i] = static_cast<std::int32_t>(std::llround(scaled));
            }
        }
        frame->pts = audioEncoded_;
        frame->duration = frames;
        if (!encode(audio_.get(), audioStream_, frame.get())) return false;
        audioEncoded_ += frames;
        offset += static_cast<std::size_t>(frames) * 2;
    }
    audioPending_.erase(audioPending_.begin(), audioPending_.begin() + static_cast<std::ptrdiff_t>(offset));
    return true;
}

bool MovieWriter::writeAudio(std::span<const float> interleaved) {
    if (!error_.empty() || finished_) return false;
    if (!audio_) {
        fail("internal error: this movie was created without a sound track", 0);
        return false;
    }
    if (interleaved.size() % 2 != 0) {
        fail("internal error: stereo audio must have an even number of values", 0);
        return false;
    }
    audioPending_.insert(audioPending_.end(), interleaved.begin(), interleaved.end());
    audioFrames_ += static_cast<std::int64_t>(interleaved.size() / 2);
    return flushAudio(false);
}

bool MovieWriter::finish() {
    if (!error_.empty() || finished_) return false;
    if (audio_ && !flushAudio(true)) return false;
    if (!encode(video_.get(), videoStream_, nullptr)) return false;
    if (audio_ && !encode(audio_.get(), audioStream_, nullptr)) return false;
    int code = av_write_trailer(format_);
    if (code < 0) {
        fail("cannot complete the file (is the disk full?)", code);
        return false;
    }
    code = avio_closep(&format_->pb);
    if (code < 0) {
        fail("cannot complete the file (is the disk full?)", code);
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(partFile_, finalFile_, ec);
    if (ec) {
        fail("cannot rename the finished file into place: " + ec.message(), 0);
        return false;
    }
    finished_ = true;
    return true;
}

MovieWriter::~MovieWriter() {
    video_.reset();
    audio_.reset();
    if (format_) {
        if (format_->pb) avio_closep(&format_->pb);
        avformat_free_context(format_);
    }
    if (!finished_ && !partFile_.empty()) {
        std::error_code ec;
        std::filesystem::remove(partFile_, ec);
    }
}

}  // namespace tbr::media
