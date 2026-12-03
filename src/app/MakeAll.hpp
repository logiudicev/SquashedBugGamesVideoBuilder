// "Captures and a song in, everything out": creates a project, builds the edit
// automatically, renders every requested format and writes the thumbnail.
// Each step runs as its own tbr_studio process, the same ones the individual
// commands and the editor's export queue use, so there is one code path to trust.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tbr {

struct MakeAllOptions {
    std::vector<std::string> files;      ///< Captures and one music file.
    std::filesystem::path folder;        ///< Where everything is written.
    std::string name;                    ///< Project name; empty: the folder's name.
    std::string profile = "trailer";
    std::vector<std::string> presetIds;  ///< Empty: every shape, at 1080p (or 4K with `fourK`).
    bool fourK = false;
    bool draft = false;
    int variations = 1;                  ///< How many different edits of the same material to make.
    unsigned long long seed = 0;         ///< The first edit's seed; 0: the project's own.
    bool thumbnail = true;
    std::string filePrefix = "video";    ///< What output file names start with (from the brand profile).
    std::string headline;                ///< Words beside the box on the thumbnail.
    /// Passed through unchanged to "new" and "autoedit" (e.g. --artist, --trim-top, --length).
    std::vector<std::string> newArgs, autoArgs;
    /// Passed to every step: --root, --brand, --backend when given.
    std::vector<std::string> commonArgs;
};

/// Runs every step, printing what it is doing. A failed render does not stop
/// the others. Returns the process exit code: 0 only if everything succeeded.
[[nodiscard]] int makeAll(const MakeAllOptions& options);

}  // namespace tbr
