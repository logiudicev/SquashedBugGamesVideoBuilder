#include "app/SoundPictures.hpp"

#include "core/PathText.hpp"

#include <format>

namespace tbr {

SoundPictures::~SoundPictures() {
    for (auto& [key, job] : jobs_) job->cancel = true;
    for (auto& [key, job] : jobs_) {
        if (job->worker.joinable()) job->worker.join();
    }
}

const editor::SoundPicture* SoundPictures::get(const std::filesystem::path& file, const editor::SoundPictureOptions& options) {
    if (file.empty()) return nullptr;
    const std::string key = options.beats ? std::format("{}|beats|{}|{}", pathToUtf8(file), options.forcedBpm, options.downbeatShift) : pathToUtf8(file);
    if (const auto found = jobs_.find(key); found != jobs_.end()) {
        Job& job = *found->second;
        if (!job.done) return nullptr;
        if (job.worker.joinable()) job.worker.join();
        return &job.picture;
    }
    int reading = 0;
    for (const auto& [other, job] : jobs_) reading += job->done ? 0 : 1;
    if (reading >= 2) return nullptr;  // its turn comes on a later frame
    auto job = std::make_unique<Job>();
    Job* raw = job.get();
    editor::SoundPictureOptions mine = options;
    mine.cancel = &raw->cancel;
    raw->worker = std::thread([raw, file, mine] {
        raw->picture = editor::readSoundPicture(file, mine);
        raw->done = true;
    });
    jobs_.emplace(key, std::move(job));
    return nullptr;
}

}  // namespace tbr
