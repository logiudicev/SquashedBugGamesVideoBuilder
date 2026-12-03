#include "core/FramingMath.hpp"

#include <algorithm>

namespace tbr {

Box usableSource(int sourceWidth, int sourceHeight, double hudCrop, const EdgeTrim& trim) {
    hudCrop = std::clamp(hudCrop, 1.0, 1.15);
    const double width = sourceWidth / hudCrop, height = sourceHeight / hudCrop;
    Box box{(sourceWidth - width) / 2.0, (sourceHeight - height) / 2.0, width, height};
    // Edge strips are measured on the whole picture and can only shrink the box.
    const auto edge = [](double value) { return std::clamp(value, 0.0, 0.35); };
    const double left = std::max(box.x, sourceWidth * edge(trim.left));
    const double top = std::max(box.y, sourceHeight * edge(trim.top));
    const double right = std::min(box.x + box.width, sourceWidth * (1.0 - edge(trim.right)));
    const double bottom = std::min(box.y + box.height, sourceHeight * (1.0 - edge(trim.bottom)));
    return {left, top, right - left, bottom - top};
}

Box cropToShape(const Box& bounds, double shapeWidth, double shapeHeight, double zoom, double centerX, double centerY) {
    zoom = std::max(zoom, 1.0);
    Box crop;
    // Compare the shapes by cross-multiplying, so equal shapes fill exactly.
    if (bounds.width * shapeHeight >= bounds.height * shapeWidth) {
        crop.height = bounds.height / zoom;
        crop.width = crop.height * shapeWidth / shapeHeight;
    } else {
        crop.width = bounds.width / zoom;
        crop.height = crop.width * shapeHeight / shapeWidth;
    }
    crop.x = bounds.x + centerX * bounds.width - crop.width / 2.0;
    crop.y = bounds.y + centerY * bounds.height - crop.height / 2.0;
    crop.x = std::clamp(crop.x, bounds.x, bounds.x + bounds.width - crop.width);
    crop.y = std::clamp(crop.y, bounds.y, bounds.y + bounds.height - crop.height);
    return crop;
}

FramingResult computeFraming(int sourceWidth, int sourceHeight, double hudCrop, const Framing& framing,
                             int outputWidth, int outputHeight, const EdgeTrim& trim) {
    FramingResult result;
    const Box usable = usableSource(sourceWidth, sourceHeight, hudCrop, trim);
    const Box frame{0, 0, static_cast<double>(outputWidth), static_cast<double>(outputHeight)};

    if (framing.mode == FramingMode::Fill) {
        result.source = cropToShape(usable, outputWidth, outputHeight, framing.zoom, framing.centerX, framing.centerY);
        result.target = frame;
        return result;
    }

    // Fit: the whole usable picture, as large as the frame allows. Zooming in
    // enlarges it; whatever would leave the frame is cropped from the source.
    Box target = cropToShape(frame, usable.width, usable.height, 1.0, 0.5, 0.5);
    Box source = usable;
    const double zoom = std::max(framing.zoom, 1.0);
    if (zoom > 1.0) {
        const double width = std::min(target.width * zoom, frame.width);
        const double height = std::min(target.height * zoom, frame.height);
        const double scale = target.width * zoom / usable.width;  // output pixels per source pixel
        source.width = width / scale;
        source.height = height / scale;
        source.x = std::clamp(usable.x + framing.centerX * usable.width - source.width / 2.0, usable.x,
                              usable.x + usable.width - source.width);
        source.y = std::clamp(usable.y + framing.centerY * usable.height - source.height / 2.0, usable.y,
                              usable.y + usable.height - source.height);
        target = {(frame.width - width) / 2.0, (frame.height - height) / 2.0, width, height};
    }
    result.source = source;
    result.target = target;
    if (framing.mode == FramingMode::BlurFit) {
        const bool fillsFrame = target.width >= frame.width - 0.5 && target.height >= frame.height - 0.5;
        result.background = !fillsFrame;
        result.backgroundSource = cropToShape(usable, outputWidth, outputHeight, 1.0, 0.5, 0.5);
    }
    return result;
}

}  // namespace tbr
