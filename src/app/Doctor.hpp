// The system check: proves every library, bundled asset and (optionally) the
// 4K GPU path works on this machine. Shared by `--doctor` and the interface.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tbr {

enum class CheckStatus { Ok, Warning, Failed };

struct Check {
    std::string group;   ///< "Libraries", "Encoders", "Assets", "GPU".
    std::string name;
    CheckStatus status = CheckStatus::Ok;
    std::string detail;
};

struct DoctorOptions {
    std::filesystem::path root;     ///< Folder holding assets/ and config/; may be empty if not found.
    std::filesystem::path brandFile;
};

/// Library versions, encoders and decoders, bundled fonts, brand profile.
[[nodiscard]] std::vector<Check> runSystemChecks(const DoctorOptions& options);

/// Opens a hidden window, starts the GPU backend and renders a 4K frame offscreen.
[[nodiscard]] std::vector<Check> runGpuChecks(const std::string& backend);

/// Prints the checks as aligned text. Returns the number that failed.
int printChecks(const std::vector<Check>& checks);

}  // namespace tbr
