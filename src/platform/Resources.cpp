#include "platform/Resources.hpp"

#include "core/PathText.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cstdlib>
#include <system_error>

namespace tbr {
namespace fs = std::filesystem;

namespace {

bool isRoot(const fs::path& dir) {
    std::error_code ec;
    return !dir.empty() && fs::is_directory(dir / "assets" / "fonts", ec);
}

}  // namespace

std::optional<fs::path> findResourceRoot(const fs::path& overrideDir) {
    std::error_code ec;
    if (!overrideDir.empty()) {
        // An explicit choice is never silently replaced by a guess.
        if (isRoot(overrideDir)) return fs::absolute(overrideDir, ec).lexically_normal();
        return std::nullopt;
    }
    if (const char* env = std::getenv("TBR_STUDIO_ROOT"); env && *env) {
        const fs::path dir = pathFromUtf8(env);
        if (isRoot(dir)) return fs::absolute(dir, ec).lexically_normal();
        return std::nullopt;
    }
    if (const char* base = SDL_GetBasePath()) {
        fs::path dir = pathFromUtf8(base);
        for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
            if (isRoot(dir)) return dir.lexically_normal();
            const fs::path parent = dir.parent_path();
            // "build/debug/" has a trailing separator; its parent is itself minus the slash.
            dir = (parent == dir) ? fs::path{} : parent;
        }
    }
    return std::nullopt;
}

fs::path logFolder() {
    fs::path folder;
    if (char* pref = SDL_GetPrefPath("Squashed Bug Games", "TBR Trailer Studio")) {
        folder = pathFromUtf8(pref) / "logs";
        SDL_free(pref);
    }
    return folder;
}


}  // namespace tbr
