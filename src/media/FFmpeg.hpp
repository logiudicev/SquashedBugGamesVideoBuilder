// Shared FFmpeg plumbing: headers, owning pointers, error text, time conversion.
#pragma once

#include "core/Time.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <filesystem>
#include <memory>
#include <string>

namespace tbr::media {

struct FormatInputCloser { void operator()(AVFormatContext* p) const { avformat_close_input(&p); } };
struct CodecContextFree { void operator()(AVCodecContext* p) const { avcodec_free_context(&p); } };
struct FrameFree { void operator()(AVFrame* p) const { av_frame_free(&p); } };
struct PacketFree { void operator()(AVPacket* p) const { av_packet_free(&p); } };
struct SwsFree { void operator()(SwsContext* p) const { sws_free_context(&p); } };
struct SwrFree { void operator()(SwrContext* p) const { swr_free(&p); } };

using FormatInputPtr = std::unique_ptr<AVFormatContext, FormatInputCloser>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextFree>;
using FramePtr = std::unique_ptr<AVFrame, FrameFree>;
using PacketPtr = std::unique_ptr<AVPacket, PacketFree>;
using SwsPtr = std::unique_ptr<SwsContext, SwsFree>;
using SwrPtr = std::unique_ptr<SwrContext, SwrFree>;

/// Human-readable text for an FFmpeg error code.
[[nodiscard]] std::string errorText(int code);

/// The file name as FFmpeg wants it: UTF-8 on every platform.
[[nodiscard]] std::string urlFor(const std::filesystem::path& file);

inline constexpr AVRational kTickBase{1, static_cast<int>(kTicksPerSecond)};

/// Converts a timestamp in `base` units to exact ticks (rounded to nearest).
[[nodiscard]] inline Time toTime(std::int64_t value, AVRational base) {
    return Time{av_rescale_q(value, base, kTickBase)};
}

/// Sends FFmpeg's own log output through tbr::log (warnings and errors only).
void routeLogging();

}  // namespace tbr::media
