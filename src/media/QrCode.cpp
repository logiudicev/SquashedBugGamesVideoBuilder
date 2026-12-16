#include "media/QrCode.hpp"

#include <qrcodegen.hpp>

#include <algorithm>
#include <cstring>
#include <optional>

namespace tbr::media {
namespace {

constexpr int kQuietZone = 4;

std::optional<qrcodegen::QrCode> encode(const std::string& text) {
    if (text.empty()) return std::nullopt;
    try {
        return qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    } catch (const qrcodegen::data_too_long&) {
        return std::nullopt;
    }
}

}  // namespace

int qrCodeSize(const std::string& text) {
    const auto code = encode(text);
    return code ? code->getSize() + kQuietZone * 2 : 0;
}

Image makeQrCode(const std::string& text, int scale) {
    const auto code = encode(text);
    if (!code) return {};
    scale = std::max(1, scale);
    const int modules = code->getSize() + kQuietZone * 2;
    Image image(modules * scale, modules * scale);
    std::memset(image.pixels.data(), 255, image.pixels.size());
    for (int my = 0; my < code->getSize(); ++my) {
        for (int mx = 0; mx < code->getSize(); ++mx) {
            if (!code->getModule(mx, my)) continue;
            for (int y = 0; y < scale; ++y) {
                std::uint8_t* row = image.row((my + kQuietZone) * scale + y);
                for (int x = 0; x < scale; ++x) {
                    std::uint8_t* px = row + static_cast<std::size_t>((mx + kQuietZone) * scale + x) * 4;
                    px[0] = px[1] = px[2] = 0;
                }
            }
        }
    }
    return image;
}

}  // namespace tbr::media
