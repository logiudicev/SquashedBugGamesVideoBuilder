#include "media/Image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace tbr::media {

void Image::clearBlack() {
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = pixels[i + 1] = pixels[i + 2] = 0;
        pixels[i + 3] = 255;
    }
}

FitRect fitInside(int sourceWidth, int sourceHeight, int targetWidth, int targetHeight) {
    FitRect rect;
    if (sourceWidth <= 0 || sourceHeight <= 0 || targetWidth <= 0 || targetHeight <= 0) return rect;
    // Compare aspect ratios with integers so that equal shapes fill exactly.
    const std::int64_t lhs = static_cast<std::int64_t>(sourceWidth) * targetHeight;
    const std::int64_t rhs = static_cast<std::int64_t>(sourceHeight) * targetWidth;
    if (lhs >= rhs) {
        rect.width = targetWidth;
        rect.height = static_cast<int>((static_cast<std::int64_t>(targetWidth) * sourceHeight + sourceWidth / 2) /
                                       sourceWidth);
    } else {
        rect.height = targetHeight;
        rect.width = static_cast<int>((static_cast<std::int64_t>(targetHeight) * sourceWidth + sourceHeight / 2) /
                                      sourceHeight);
    }
    rect.width = std::clamp(rect.width & ~1, 2, targetWidth);
    rect.height = std::clamp(rect.height & ~1, 2, targetHeight);
    rect.x = (targetWidth - rect.width) / 2;
    rect.y = (targetHeight - rect.height) / 2;
    return rect;
}

FrameConverter::FrameConverter() = default;
FrameConverter::~FrameConverter() = default;

std::string FrameConverter::convert(AVFrame* frame, ColorInterpretation color, ScaleFilter filter, Image& out, int x,
                                    int y, int width, int height) {
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > out.width || y + height > out.height) {
        return "internal error: conversion target lies outside the image";
    }
    if (!scaler_) {
        scaler_.reset(sws_alloc_context());
        if (!scaler_) return "out of memory";
        scaler_->threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    }
    scaler_->flags = filter == ScaleFilter::Fast
                         ? SWS_FAST_BILINEAR
                         : (filter == ScaleFilter::PixelSharp ? SWS_POINT : SWS_LANCZOS) | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT |
                               SWS_FULL_CHR_H_INP;

    if (!scaled_ || scaled_->width != width || scaled_->height != height) {
        scaled_.reset(av_frame_alloc());
        if (!scaled_) return "out of memory";
        scaled_->format = AV_PIX_FMT_RGBA;
        scaled_->width = width;
        scaled_->height = height;
        if (const int code = av_frame_get_buffer(scaled_.get(), 0); code < 0) {
            scaled_.reset();
            return "out of memory: " + errorText(code);
        }
    }
    // Describe both sides completely, so nothing is left to swscale's defaults.
    switch (color.matrix) {
        case ColorMatrix::BT709: frame->colorspace = AVCOL_SPC_BT709; break;
        case ColorMatrix::BT601: frame->colorspace = AVCOL_SPC_SMPTE170M; break;
        case ColorMatrix::BT2020: frame->colorspace = AVCOL_SPC_BT2020_NCL; break;
        case ColorMatrix::RGB: frame->colorspace = AVCOL_SPC_RGB; break;
    }
    frame->color_range = color.range == ColorRange::Full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    // Only the matrix and range are converted. Primaries and transfer are
    // declared equal on both sides so that no gamut or gamma mapping happens.
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_BT709;
    scaled_->colorspace = AVCOL_SPC_RGB;
    scaled_->color_range = AVCOL_RANGE_JPEG;
    scaled_->color_primaries = AVCOL_PRI_BT709;
    scaled_->color_trc = AVCOL_TRC_BT709;

    if (const int code = sws_scale_frame(scaler_.get(), scaled_.get(), frame); code < 0) {
        return "cannot convert the frame to RGB: " + errorText(code);
    }
    for (int row = 0; row < height; ++row) {
        std::memcpy(out.at(x, y + row), scaled_->data[0] + static_cast<std::ptrdiff_t>(row) * scaled_->linesize[0],
                    static_cast<std::size_t>(width) * 4);
    }
    return {};
}

bool hasTransparency(const Image& image) {
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) {
        if (image.pixels[i] < 250) return true;
    }
    return false;
}

void featherEdges(Image& image, double fraction) {
    if (image.empty() || fraction <= 0.0) return;
    const double band = std::max(1.0, fraction * std::min(image.width, image.height));
    // Smoothstep of the distance to the nearest edge, measured from pixel centers.
    const auto ramp = [band](double distance) {
        const double t = std::clamp(distance / band, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    std::vector<double> across(static_cast<std::size_t>(image.width)), down(static_cast<std::size_t>(image.height));
    for (int x = 0; x < image.width; ++x) across[static_cast<std::size_t>(x)] = ramp(std::min(x + 0.5, image.width - x - 0.5));
    for (int y = 0; y < image.height; ++y) down[static_cast<std::size_t>(y)] = ramp(std::min(y + 0.5, image.height - y - 0.5));
    for (int y = 0; y < image.height; ++y) {
        std::uint8_t* p = image.row(y);
        for (int x = 0; x < image.width; ++x, p += 4) {
            const double keep = across[static_cast<std::size_t>(x)] * down[static_cast<std::size_t>(y)];
            p[3] = static_cast<std::uint8_t>(std::lround(p[3] * keep));
        }
    }
}

}  // namespace tbr::media
