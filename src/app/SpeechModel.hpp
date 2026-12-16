// The speech model for captions: where it lives and how it gets there.
// It is downloaded once, on request, with the system's curl (present on
// Windows 10 and later, macOS and nearly every Linux), into the app's own
// folder. Nothing is uploaded; the recording never leaves the computer.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

namespace tbr {

/// Where the downloaded model goes (it may not be there yet). Empty if the
/// app has no folder of its own.
std::filesystem::path downloadedSpeechModel();

/// The model to use: `chosen` if set, else the downloaded one if it is there.
/// Empty when there is none.
std::filesystem::path speechModelToUse(const std::filesystem::path& chosen);

struct ModelDownload {
    std::atomic<std::uintmax_t> received{0};
    std::uintmax_t total = 0;
    std::atomic<bool> cancel{false};
};

/// Downloads the model to downloadedSpeechModel(), filling `progress` as it
/// goes. Blocks; run it on a worker thread. Returns an error, or empty.
std::string downloadSpeechModel(ModelDownload& progress);

}  // namespace tbr
