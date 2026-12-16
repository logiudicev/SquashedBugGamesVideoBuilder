#pragma once
// QR codes for the end card's links, drawn with Project Nayuki's generator
// (third_party/qrcodegen, MIT license).

#include "media/Image.hpp"

#include <string>

namespace tbr::media {

/// The QR code for `text` as black squares on white, with the standard quiet
/// zone of four squares all round, each square `scale` pixels wide. Medium
/// error correction (15 %), raised where that costs no extra size. Empty if
/// the text is too long for any QR code.
[[nodiscard]] Image makeQrCode(const std::string& text, int scale);

/// How many squares wide the code for `text` is, quiet zone included; 0 if too long.
[[nodiscard]] int qrCodeSize(const std::string& text);

}  // namespace tbr::media
