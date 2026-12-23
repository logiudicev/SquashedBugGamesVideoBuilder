#include "media/AudioReader.hpp"

#include "core/PathText.hpp"

#include <algorithm>
#include <cstring>

namespace tbr::media {
namespace {

/// Timestamps that disagree with the running position by less than this are
/// rounding noise (Matroska stores milliseconds) and are ignored; larger
/// differences are real gaps or overlaps and are corrected.
constexpr std::int64_t kToleranceFrames = 480;  // 10 ms

}  // namespace

AudioReader::~AudioReader() = default;

std::unique_ptr<AudioReader> AudioReader::open(const MediaInfo& info, std::string& error) {
    const std::string file = pathToUtf8(info.file);
    if (!info.audio) {
        error = file + ": the file has no audio";
        return nullptr;
    }
    std::unique_ptr<AudioReader> reader(new AudioReader());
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
    if (info.audio->streamIndex < 0 || info.audio->streamIndex >= static_cast<int>(raw->nb_streams)) {
        error = file + ": the file changed since it was probed";
        return nullptr;
    }
    reader->stream_ = raw->streams[info.audio->streamIndex];
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        if (static_cast<int>(i) != info.audio->streamIndex) raw->streams[i]->discard = AVDISCARD_ALL;
    }

    const AVCodec* decoder = avcodec_find_decoder(reader->stream_->codecpar->codec_id);
    if (!decoder) {
        error = file + ": no decoder for " + info.audio->codec + " in this build";
        return nullptr;
    }
    reader->codec_.reset(avcodec_alloc_context3(decoder));
    avcodec_parameters_to_context(reader->codec_.get(), reader->stream_->codecpar);
    reader->codec_->pkt_timebase = reader->stream_->time_base;
    if (code = avcodec_open2(reader->codec_.get(), decoder, nullptr); code < 0) {
        error = file + ": cannot start the " + info.audio->codec + " decoder: " + errorText(code);
        return nullptr;
    }
    reader->packet_.reset(av_packet_alloc());
    reader->frame_.reset(av_frame_alloc());
    return reader;
}

void AudioReader::appendSilence(std::int64_t frames) {
    if (frames <= 0) return;
    queue_.insert(queue_.end(), static_cast<std::size_t>(frames) * kAudioChannels, 0.0f);
    produced_ += frames;
}

void AudioReader::drainResampler() {
    if (!resampler_) return;
    for (;;) {
        const std::size_t before = queue_.size();
        const int room = 4096;
        queue_.resize(before + static_cast<std::size_t>(room) * kAudioChannels);
        auto* out = reinterpret_cast<std::uint8_t*>(queue_.data() + before);
        const int got = swr_convert(resampler_.get(), &out, room, nullptr, 0);
        queue_.resize(before + static_cast<std::size_t>(std::max(got, 0)) * kAudioChannels);
        if (got <= 0) break;
        produced_ += got;
    }
}

void AudioReader::appendConverted(const AVFrame* frame) {
    // (Re)create the resampler when the stream's format becomes known or
    // changes part way: two files joined end to end can go from stereo to
    // mono, or to another sample rate. Converting the new frames as the old
    // kind would read channels that are not there.
    if (resampler_ && (frame->format != resamplerFormat_ || frame->sample_rate != resamplerRate_ || frame->ch_layout.nb_channels != resamplerChannels_)) {
        drainResampler();
        resampler_.reset();
    }
    if (!resampler_) {
        resamplerFormat_ = frame->format;
        resamplerRate_ = frame->sample_rate;
        resamplerChannels_ = frame->ch_layout.nb_channels;
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout input{};
        if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
            av_channel_layout_default(&input, frame->ch_layout.nb_channels);
        } else {
            av_channel_layout_copy(&input, &frame->ch_layout);
        }
        SwrContext* raw = nullptr;
        int code = swr_alloc_set_opts2(&raw, &stereo, AV_SAMPLE_FMT_FLT, static_cast<int>(kAudioRate.num), &input,
                                       static_cast<AVSampleFormat>(frame->format), frame->sample_rate, 0, nullptr);
        // A mono file is the same sound in both speakers at its own level,
        // not a center channel lowered by 3 dB on each side.
        if (code >= 0 && input.nb_channels == 1) {
            const double bothSides[2] = {1.0, 1.0};  // [left][mono], [right][mono]
            code = swr_set_matrix(raw, bothSides, 1);
        }
        av_channel_layout_uninit(&input);
        if (code >= 0) code = swr_init(raw);
        if (code < 0) {
            swr_free(&raw);
            error_ = pathToUtf8(info_.file) + ": cannot set up audio conversion: " + errorText(code);
            return;
        }
        resampler_.reset(raw);
    }

    // Where does this frame belong on the timeline?
    if (frame->pts != AV_NOPTS_VALUE) {
        const Time pts = toTime(frame->pts, stream_->time_base) - info_.origin;
        const std::int64_t want = kAudioRate.indexAt(kAudioRate.snapNearest(pts));
        if (!producedValid_) {
            // First frame after open or seek: place it exactly. `position_`
            // is where the caller expects the next sample to be.
            producedValid_ = true;
            if (want > position_) {
                // The audio starts later than that: fill up to it with silence.
                produced_ = position_;
                appendSilence(want - position_);
            } else {
                // It starts earlier: the part before position_ is dropped below.
                produced_ = want;
                discardBefore_ = position_;
            }
        } else {
            const std::int64_t pendingInside =
                swr_get_delay(resampler_.get(), kAudioRate.num);  // frames still inside the resampler
            const std::int64_t arrives = produced_ + pendingInside;
            if (want - arrives > kToleranceFrames) {
                drainResampler();
                appendSilence(want - produced_);
            } else if (arrives - want > kToleranceFrames) {
                // Overlap: emit what is buffered, then drop the repeated span.
                drainResampler();
                discardBefore_ = std::max(discardBefore_, produced_);
                produced_ = want;
            }
        }
    } else if (!producedValid_) {
        producedValid_ = true;
        produced_ = position_;
    }

    const std::int64_t maxOut = swr_get_out_samples(resampler_.get(), frame->nb_samples);
    const std::size_t before = queue_.size();
    queue_.resize(before + static_cast<std::size_t>(maxOut) * kAudioChannels);
    auto* out = reinterpret_cast<std::uint8_t*>(queue_.data() + before);
    const int got = swr_convert(resampler_.get(), &out, static_cast<int>(maxOut),
                                const_cast<const std::uint8_t**>(frame->extended_data), frame->nb_samples);
    if (got < 0) {
        queue_.resize(before);
        error_ = pathToUtf8(info_.file) + ": audio conversion failed: " + errorText(got);
        return;
    }
    queue_.resize(before + static_cast<std::size_t>(got) * kAudioChannels);

    // Drop anything that falls before the trim point (pre-roll, overlap, seek).
    const std::int64_t first = produced_;
    produced_ += got;
    if (first < discardBefore_) {
        const std::int64_t drop = std::min<std::int64_t>(discardBefore_ - first, got);
        queue_.erase(queue_.begin() + static_cast<std::ptrdiff_t>(before),
                     queue_.begin() + static_cast<std::ptrdiff_t>(before + static_cast<std::size_t>(drop) * kAudioChannels));
    }
}

bool AudioReader::decodeMore() {
    if (finished_ || !error_.empty()) return false;
    for (;;) {
        int code = avcodec_receive_frame(codec_.get(), frame_.get());
        if (code == 0) {
            appendConverted(frame_.get());
            av_frame_unref(frame_.get());
            return error_.empty();
        }
        if (code == AVERROR_EOF || (code == AVERROR(EAGAIN) && draining_)) {
            const std::int64_t before = produced_;
            const std::size_t sizeBefore = queue_.size();
            drainResampler();
            // The resampler's tail obeys the trim point too.
            if (before < discardBefore_) {
                const std::int64_t drop = std::min(discardBefore_ - before, produced_ - before);
                queue_.erase(queue_.begin() + static_cast<std::ptrdiff_t>(sizeBefore),
                             queue_.begin() + static_cast<std::ptrdiff_t>(sizeBefore + static_cast<std::size_t>(drop) * kAudioChannels));
            }
            finished_ = true;
            return false;
        }
        if (code == AVERROR_INVALIDDATA && ++badFrames_ < 200) continue;  // one damaged frame is skipped, not the whole file
        if (code != AVERROR(EAGAIN)) {
            error_ = pathToUtf8(info_.file) + ": audio decoding failed: " + errorText(code);
            return false;
        }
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
                error_ = pathToUtf8(info_.file) + ": audio decoding failed: " + errorText(code);
                return false;
            }
        }
        av_packet_unref(packet_.get());
    }
}

std::size_t AudioReader::read(float* out, std::size_t frames) {
    std::size_t written = 0;
    while (written < frames) {
        const std::size_t available = (queue_.size() - queueStart_) / kAudioChannels;
        if (available == 0) {
            queue_.clear();
            queueStart_ = 0;
            if (!decodeMore() && queue_.empty()) break;
            continue;
        }
        const std::size_t take = std::min(available, frames - written);
        std::memcpy(out + written * kAudioChannels, queue_.data() + queueStart_,
                    take * kAudioChannels * sizeof(float));
        queueStart_ += take * kAudioChannels;
        written += take;
    }
    position_ += static_cast<std::int64_t>(written);
    return written;
}

bool AudioReader::seek(std::int64_t frame) {
    if (!error_.empty()) return false;
    frame = std::max<std::int64_t>(frame, 0);
    // Start a quarter of a second early: lossy codecs need a run-up before
    // their output is identical to uninterrupted decoding.
    const Time preroll = kAudioRate.timeOf(std::max<std::int64_t>(frame - kAudioRate.num / 4, 0));
    const std::int64_t stamp = av_rescale_q((preroll + info_.origin).ticks(), kTickBase, stream_->time_base);
    const int code = av_seek_frame(format_.get(), stream_->index, stamp, AVSEEK_FLAG_BACKWARD);
    if (code < 0) {
        error_ = pathToUtf8(info_.file) + ": cannot seek: " + errorText(code);
        return false;
    }
    avcodec_flush_buffers(codec_.get());
    resampler_.reset();
    queue_.clear();
    queueStart_ = 0;
    producedValid_ = false;
    produced_ = 0;
    discardBefore_ = frame;
    position_ = frame;
    draining_ = false;
    finished_ = false;
    return true;
}

}  // namespace tbr::media
