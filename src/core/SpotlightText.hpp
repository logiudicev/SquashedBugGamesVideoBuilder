// Spotlight settings written as short lines of text, for the command line
// and for pasting a move list: "Rising Slash@2=boss:1:02.5-1:04, intro:3-4.2".
#pragma once

#include "core/Project.hpp"

#include <optional>
#include <string>

namespace tbr {

/// Seconds from "75", "75.5", "1:15.5" or "1:01:15". Empty if not a time.
[[nodiscard]] std::optional<Time> parseClockTime(const std::string& text);

/// A reveal style from its name: slash, strip, freeze or torn.
[[nodiscard]] std::optional<RevealStyle> parseRevealStyle(const std::string& text);

struct MoveParse {
    std::optional<Move> move;
    std::string error;  ///< Set when `move` is empty.
};

/// "NAME[@SPEED]=VIDEO:IN-OUT[, VIDEO:IN-OUT...]". VIDEO is a source id or
/// the file name of a capture in the project (with or without extension).
/// SPEED is the move's cut speed (0.5, 1, 2 or 4). The move's id is `id`.
[[nodiscard]] MoveParse parseMoveText(const std::string& text, const Project& project, const std::string& id);

/// "LABEL=URL", or just a URL (labeled by its site).
[[nodiscard]] std::optional<Link> parseLinkText(const std::string& text);

}  // namespace tbr
