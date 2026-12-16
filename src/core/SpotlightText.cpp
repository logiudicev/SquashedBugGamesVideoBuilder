#include "core/SpotlightText.hpp"

#include "core/PathText.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>

namespace tbr {
namespace {

std::string trimmed(const std::string& text) {
    std::size_t a = 0, b = text.size();
    while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
    return text.substr(a, b - a);
}

std::optional<double> number(const std::string& text) {
    if (text.empty()) return std::nullopt;
    for (const char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.') return std::nullopt;
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

}  // namespace

std::optional<Time> parseClockTime(const std::string& raw) {
    const std::string text = trimmed(raw);
    double seconds = 0;
    std::size_t start = 0;
    int parts = 0;
    for (;;) {
        const std::size_t colon = text.find(':', start);
        const std::string part = text.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
        const std::optional<double> value = number(part);
        if (!value) return std::nullopt;
        // Only the last part may have a fraction; minutes and seconds before it stay below 60.
        if (colon != std::string::npos && part.find('.') != std::string::npos) return std::nullopt;
        if (parts > 0 && *value >= 60.0) return std::nullopt;
        seconds = seconds * 60.0 + *value;
        if (++parts > 3) return std::nullopt;
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return Time::fromSecondsRounded(seconds);
}

std::optional<RevealStyle> parseRevealStyle(const std::string& text) {
    const std::string name = lower(trimmed(text));
    if (name == "slash") return RevealStyle::Slash;
    if (name == "strip" || name == "portrait strip") return RevealStyle::Strip;
    if (name == "freeze" || name == "freeze frame") return RevealStyle::Freeze;
    if (name == "torn") return RevealStyle::Torn;
    return std::nullopt;
}

MoveParse parseMoveText(const std::string& text, const Project& project, const std::string& id) {
    MoveParse result;
    const std::size_t equals = text.find('=');
    if (equals == std::string::npos) {
        result.error = "a move is written NAME=VIDEO:IN-OUT, for example \"Rising Slash=boss:12.5-15\"";
        return result;
    }
    Move move;
    move.id = id;
    std::string head = trimmed(text.substr(0, equals));
    if (const std::size_t at = head.rfind('@'); at != std::string::npos) {
        const std::optional<double> speed = number(trimmed(head.substr(at + 1)));
        if (!speed || !validCutSpeed(*speed)) {
            result.error = "the cut speed after @ must be 0.5, 1, 2 or 4";
            return result;
        }
        move.cutSpeed = *speed;
        head = trimmed(head.substr(0, at));
    }
    move.name = head;
    const std::string list = text.substr(equals + 1);
    for (std::size_t start = 0; start <= list.size();) {
        const std::size_t comma = std::min(list.find(',', start), list.size());
        const std::string item = trimmed(list.substr(start, comma - start));
        start = comma + 1;
        if (item.empty()) continue;
        // The out-point follows the last dash; the in-point follows the first
        // colon whose tail reads as a time, so a video's name may hold colons
        // (a Windows path) and dashes, and times may be written m:ss.
        const std::size_t dash = item.rfind('-');
        if (dash == std::string::npos) {
            result.error = "\"" + item + "\" needs a start and an end, as VIDEO:IN-OUT";
            return result;
        }
        const std::optional<Time> out = parseClockTime(item.substr(dash + 1));
        std::optional<Time> in;
        std::string video;
        for (std::size_t colon = item.find(':'); colon != std::string::npos && colon < dash; colon = item.find(':', colon + 1)) {
            if (const std::optional<Time> t = parseClockTime(item.substr(colon + 1, dash - colon - 1))) {
                in = t;
                video = trimmed(item.substr(0, colon));
                break;
            }
        }
        if (!in || !out) {
            result.error = "\"" + item + "\" must look like VIDEO:IN-OUT, with times such as 12.5 or 1:02.5";
            return result;
        }
        const ProjectSource* source = project.findSource(video);
        if (!source) {
            for (const ProjectSource& each : project.sources) {
                const std::string name = pathToUtf8(each.file.filename()), stem = pathToUtf8(each.file.stem());
                if (lower(name) == lower(video) || lower(stem) == lower(video)) {
                    source = &each;
                    break;
                }
            }
        }
        if (!source) {
            result.error = "there is no video called \"" + video + "\" in the project";
            return result;
        }
        if (*out <= *in) {
            result.error = "\"" + item + "\" ends before it starts";
            return result;
        }
        if (move.instances.size() >= kMaxInstances) {
            result.error = "a move can have at most " + std::to_string(kMaxInstances) + " clips";
            return result;
        }
        move.instances.push_back({source->id, *in, *out});
    }
    if (move.instances.empty()) {
        result.error = "the move \"" + move.name + "\" has no clips";
        return result;
    }
    result.move = std::move(move);
    return result;
}

std::optional<Link> parseLinkText(const std::string& raw) {
    const std::string text = trimmed(raw);
    Link link;
    // A label, if any, comes before an "=" that is not part of the address.
    const std::size_t scheme = text.find("://");
    const std::size_t equals = text.find('=');
    if (equals != std::string::npos && (scheme == std::string::npos || equals < scheme)) {
        link.label = trimmed(text.substr(0, equals));
        link.url = trimmed(text.substr(equals + 1));
    } else {
        link.url = text;
    }
    if (link.url.empty() || link.url.find(' ') != std::string::npos || link.url.find('.') == std::string::npos) return std::nullopt;
    if (link.label.empty()) {
        // The site's name: "https://www.youtube.com/@x" is "youtube.com".
        const std::string address = shortAddress(link.url);
        link.label = address.substr(0, address.find('/'));
    }
    return link;
}

std::string shortAddress(const std::string& url) {
    std::string address = trimmed(url);
    if (const std::size_t scheme = address.find("://"); scheme != std::string::npos) address = address.substr(scheme + 3);
    if (address.size() > 4 && (address.rfind("www.", 0) == 0 || address.rfind("WWW.", 0) == 0)) address = address.substr(4);
    while (!address.empty() && address.back() == '/') address.pop_back();
    return address;
}

std::string fullAddress(const std::string& url) {
    const std::string address = trimmed(url);
    if (address.empty() || address.find("://") != std::string::npos) return address;
    return "https://" + address;
}

}  // namespace tbr
