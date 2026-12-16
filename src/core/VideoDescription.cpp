#include "core/VideoDescription.hpp"

#include "core/SpotlightText.hpp"

#include <cstdio>

namespace tbr {

std::string clockText(double seconds) {
    const auto whole = static_cast<long long>(seconds);
    char text[32];
    if (whole >= 3600) {
        std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", whole / 3600, whole / 60 % 60, whole % 60);
    } else {
        std::snprintf(text, sizeof text, "%lld:%02lld", whole / 60, whole % 60);
    }
    return text;
}

std::string youtubeChapters(const std::vector<Chapter>& chapters, Rate rate) {
    std::vector<const Chapter*> kept;
    for (const Chapter& chapter : chapters) {
        if (kept.empty() || static_cast<double>(chapter.frame - kept.back()->frame) / rate.perSecond() >= 10.0) kept.push_back(&chapter);
    }
    if (kept.size() < 3 || kept.front()->frame != 0) return {};
    std::string text;
    for (const Chapter* chapter : kept) {
        text += clockText(static_cast<double>(chapter->frame) / rate.perSecond()) + " " + chapter->title + "\n";
    }
    return text;
}

std::string videoDescription(const Project& project, const Cut& cut) {
    std::string links;
    for (const Link& link : project.links) {
        if (link.url.empty()) continue;
        links += (link.label.empty() ? std::string{} : link.label + ": ") + fullAddress(link.url) + "\n";
    }
    const std::string chapters = youtubeChapters(cut.chapters, project.frameRate);
    if (links.empty()) return chapters;
    if (chapters.empty()) return links;
    return links + "\n" + chapters;
}

}  // namespace tbr
