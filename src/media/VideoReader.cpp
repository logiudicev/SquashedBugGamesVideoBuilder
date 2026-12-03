#include "media/VideoReader.hpp"

#include "core/PathText.hpp"

namespace tbr::media {

VideoReader::~VideoReader() = default;

std::unique_ptr<VideoReader> VideoReader::open(const MediaInfo& info, std::string& error) {
    const std::string file = pathToUtf8(info.file);
    if (!info.video) {
        error = file + ": the file has no video";
        return nullptr;
    }
    if (info.video->hdr) {
        error = file + ": HDR video (PQ or HLG) is not supported; record in SDR or convert the file first";
        return nullptr;
    }
    if (info.video->interlaced) {
        error = file + ": interlaced video is not supported";
        return nullptr;
    }
    if (info.video->rotationDegrees != 0) {
        error = file + ": rotated video is not supported";
        return nullptr;
    }

    std::unique_ptr<VideoReader> reader(new VideoReader());
    reader->info_ = info;

    AVFormatContext* raw = nullptr;
    int code = avformat_open_input(&raw, urlFor(info.file).c_str(), nullptr, nullptr);
    if (code < 0) {
        error = "cannot open " + file + ": " + errorText(code);
        return nullptr;
    }
    reader->format_.reset(raw);
    if (code = avformat_find_stream_info(raw, nullptr); code < 0) {
        error = file + ": cannot read stream information: " + errorText(code);
        return nullptr;
    }
    if (info.video->streamIndex < 0 || info.video->streamIndex >= static_cast<int>(raw->nb_streams)) {
        error = file + ": the file changed since it was probed";
        return nullptr;
    }
    reader->stream_ = raw->streams[info.video->streamIndex];
    // Let the demuxer drop every packet we will not decode.
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        if (static_cast<int>(i) != info.video->streamIndex) raw->streams[i]->discard = AVDISCARD_ALL;
    }

    const AVCodec* decoder = avcodec_find_decoder(reader->stream_->codecpar->codec_id);
    if (!decoder) {
        error = file + ": no decoder for " + info.video->codec + " in this build";
        return nullptr;
    }
    reader->codec_.reset(avcodec_alloc_context3(decoder));
    if (!reader->codec_) {
        error = "out of memory";
        return nullptr;
    }
    avcodec_parameters_to_context(reader->codec_.get(), reader->stream_->codecpar);
    reader->codec_->pkt_timebase = reader->stream_->time_base;
    reader->codec_->thread_count = 0;  // one thread per core
    reader->codec_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (code = avcodec_open2(reader->codec_.get(), decoder, nullptr); code < 0) {
        error = file + ": cannot start the " + info.video->codec + " decoder: " + errorText(code);
        return nullptr;
    }
    reader->packet_.reset(av_packet_alloc());
    return reader;
}

bool VideoReader::next(AVFrame* frame, Time& pts) {
    av_frame_unref(frame);
    if (finished_ || !error_.empty()) return false;
    for (;;) {
        int code = avcodec_receive_frame(codec_.get(), frame);
        if (code == 0) {
            const std::int64_t stamp =
                frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
            if (stamp == AV_NOPTS_VALUE) {
                error_ = pathToUtf8(info_.file) + ": a frame has no timestamp";
                return false;
            }
            pts = toTime(stamp, stream_->time_base) - info_.origin;
            return true;
        }
        if (code == AVERROR_EOF) {
            finished_ = true;
            return false;
        }
        if (code != AVERROR(EAGAIN)) {
            error_ = pathToUtf8(info_.file) + ": decoding failed: " + errorText(code);
            return false;
        }
        if (draining_) {
            finished_ = true;
            return false;
        }
        // The decoder wants more input.
        code = av_read_frame(format_.get(), packet_.get());
        if (code == AVERROR_EOF) {
            draining_ = true;
            avcodec_send_packet(codec_.get(), nullptr);
            continue;
        }
        if (code < 0) {
            error_ = pathToUtf8(info_.file) + ": reading failed: " + errorText(code);
            return false;
        }
        if (packet_->stream_index == stream_->index) {
            code = avcodec_send_packet(codec_.get(), packet_.get());
            if (code < 0 && code != AVERROR(EAGAIN) && code != AVERROR_INVALIDDATA) {
                av_packet_unref(packet_.get());
                error_ = pathToUtf8(info_.file) + ": decoding failed: " + errorText(code);
                return false;
            }
            // A damaged packet (INVALIDDATA) is skipped; the decoder conceals it.
        }
        av_packet_unref(packet_.get());
    }
}

bool VideoReader::seek(Time target) {
    if (!error_.empty()) return false;
    const std::int64_t stamp = av_rescale_q((target + info_.origin).ticks(), kTickBase, stream_->time_base);
    const int code = av_seek_frame(format_.get(), stream_->index, stamp, AVSEEK_FLAG_BACKWARD);
    if (code < 0) {
        error_ = pathToUtf8(info_.file) + ": cannot seek: " + errorText(code);
        return false;
    }
    avcodec_flush_buffers(codec_.get());
    draining_ = false;
    finished_ = false;
    return true;
}

ConformedVideo::ConformedVideo(std::unique_ptr<VideoReader> reader, Rate rate)
    : reader_(std::move(reader)), rate_(rate), current_(av_frame_alloc()), pending_(av_frame_alloc()) {
    decodePending();
}

void ConformedVideo::decodePending() {
    havePending_ = !ended_ && reader_->next(pending_.get(), pendingPts_);
    if (!havePending_) ended_ = true;
}

AVFrame* ConformedVideo::frame(std::int64_t index) { return frameAtTime(rate_.timeOf(index)); }

bool ConformedVideo::seekTo(Time target) {
    if (!reader_->seek(target)) return false;
    selector_ = NearestFrameSelector{};
    ended_ = false;
    havePending_ = false;
    decodePending();
    return true;
}

AVFrame* ConformedVideo::frameAtTime(Time target) {
    while (havePending_ && selector_.wantsNext(target, pendingPts_)) {
        std::swap(current_, pending_);
        selector_.push(pendingPts_);
        ++distinct_;
        decodePending();
    }
    return selector_.hasFrame() ? current_.get() : nullptr;
}

}  // namespace tbr::media
