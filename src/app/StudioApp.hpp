// The interactive application shell.
#pragma once

#include <filesystem>
#include <string>

namespace tbr {

struct StudioOptions {
    std::filesystem::path root;       ///< Folder holding assets/ and config/.
    std::filesystem::path brandFile;  ///< Brand profile to load.
    std::string backend = "auto";     ///< GPU backend name.
    std::filesystem::path project;    ///< Project to open at start; may be empty.
    /// When set, render a few frames, save a PNG of the window here and exit.
    /// Used by automated checks; leave empty for normal use.
    std::filesystem::path screenshot;
    int screenshotFrame = 8;          ///< Which interface frame to capture.
    std::string screenshotPanel;      ///< Bring this panel to the front first, e.g. "Auto Edit".
    bool autoPlay = false;            ///< Start playback at once (automated checks).
};

/// Runs the interface until the window is closed. Returns a process exit code.
int runStudio(const StudioOptions& options);

}  // namespace tbr
