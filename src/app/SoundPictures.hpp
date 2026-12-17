// The waveforms and beat grids the timeline draws, read in the background and
// kept for as long as the editor runs.
#pragma once

#include "editor/SoundPicture.hpp"

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <thread>

namespace tbr {

class SoundPictures {
public:
    SoundPictures() = default;
    SoundPictures(const SoundPictures&) = delete;
    SoundPictures& operator=(const SoundPictures&) = delete;
    ~SoundPictures();

    /// The picture of `file` read with `options`, or nullptr while it is
    /// being read or waiting its turn (two files are read at a time).
    /// `options.cancel` is ignored.
    [[nodiscard]] const editor::SoundPicture* get(const std::filesystem::path& file, const editor::SoundPictureOptions& options);

private:
    struct Job {
        std::atomic<bool> done{false};
        std::atomic<bool> cancel{false};
        editor::SoundPicture picture;
        std::thread worker;
    };
    std::map<std::string, std::unique_ptr<Job>> jobs_;
};

}  // namespace tbr
