#include "editor/AutoEditJob.hpp"

#include "core/PathText.hpp"
#include "media/AudioReader.hpp"

#include <memory>

namespace tbr::editor {

std::vector<analysis::MaskRect> maskPreset(MaskPreset preset) {
    switch (preset) {
        case MaskPreset::TopAndBottomBars: return {{0.0, 0.0, 1.0, 0.12}, {0.0, 0.88, 1.0, 0.12}};
        case MaskPreset::Corners:
            return {{0.0, 0.0, 0.28, 0.16}, {0.72, 0.0, 0.28, 0.16}, {0.0, 0.84, 0.28, 0.16}, {0.72, 0.84, 0.28, 0.16}};
        case MaskPreset::None:
        default: return {};
    }
}

AutoEditJobResult runAutoEdit(const AutoEditJobOptions& options) {
    AutoEditJobResult result;
    const Project& project = options.project;
    const auto report = [&](double progress, const std::string& stage) {
        return !options.progress || options.progress(progress, stage);
    };
    if (project.sources.empty()) {
        result.error = "add some footage first";
        return result;
    }

    // Footage takes nearly all the time, so it gets 85 % of the progress bar.
    std::vector<std::unique_ptr<analysis::FootageAnalysis>> analyses;
    std::vector<AutoEditSource> sources;
    const auto count = static_cast<double>(project.sources.size());
    const bool spotlight = project.mode == ProjectMode::Spotlight;
    // A spotlight shows only the clips marked for its moves: only their videos need watching.
    const auto needed = [&](const std::string& id) {
        if (!spotlight) return true;
        for (const Move& move : project.spotlight.moves) {
            for (const MoveInstance& instance : move.instances) {
                if (instance.source == id) return true;
            }
        }
        return false;
    };
    for (std::size_t i = 0; i < project.sources.size(); ++i) {
        const ProjectSource& source = project.sources[i];
        if (!needed(source.id)) continue;
        const std::string stage = "Watching " + pathToUtf8(source.file.filename());
        if (!report(0.85 * static_cast<double>(i) / count, stage)) {
            result.error = "canceled";
            return result;
        }
        analysis::AnalyzeOptions analyze;
        analyze.masks = options.masks;
        // Whatever is trimmed away will never be seen, so it must not count as action either.
        const EdgeTrim& trim = source.trim;
        if (trim.top > 0) analyze.masks.push_back({0.0, 0.0, 1.0, trim.top});
        if (trim.bottom > 0) analyze.masks.push_back({0.0, 1.0 - trim.bottom, 1.0, trim.bottom});
        if (trim.left > 0) analyze.masks.push_back({0.0, 0.0, trim.left, 1.0});
        if (trim.right > 0) analyze.masks.push_back({1.0 - trim.right, 0.0, trim.right, 1.0});
        analyze.progress = [&](double p) { return report(0.85 * (static_cast<double>(i) + p) / count, stage); };
        analysis::AnalyzeResult analyzed = analysis::analyzeFootageCached(source.file, options.cacheDir, analyze);
        if (!analyzed.ok()) {
            result.error = analyzed.error;
            return result;
        }
        analyses.push_back(std::make_unique<analysis::FootageAnalysis>(std::move(*analyzed.analysis)));
        sources.push_back({source.id, analyses.back().get()});
    }

    AutoEditOptions edit;
    edit.profile = options.profile;
    edit.seed = options.seed;
    edit.frameRate = project.frameRate;
    edit.bodySeconds = options.bodySeconds;
    edit.callouts = options.callouts;
    edit.studioCard = options.studioCard;
    // The song credit occupies the bottom of the frame for the first six seconds.
    if (!project.music.empty() && project.musicCredit.visible()) edit.calloutsNotBeforeSeconds = 6.0;
    if (options.keepLocked && options.cutIndex < project.cuts.size()) edit.keepLockedFrom = &project.cuts[options.cutIndex];

    Time musicLength{};
    if (!project.music.empty()) {
        if (!report(0.86, "Listening to the music")) {
            result.error = "canceled";
            return result;
        }
        const media::ProbeResult probed = media::probe(project.music);
        if (!probed.ok()) {
            result.error = probed.error;
            return result;
        }
        musicLength = probed.info->duration;
        std::string error;
        std::unique_ptr<media::AudioReader> reader = media::AudioReader::open(*probed.info, error);
        if (!reader) {
            result.error = error;
            return result;
        }
        // Ten minutes is far more than any trailer needs and bounds the memory.
        constexpr std::size_t kMaxFrames = 48000u * 600u;
        std::vector<float> mono, chunk(8192 * 2);
        for (;;) {
            const std::size_t got = reader->read(chunk.data(), 8192);
            for (std::size_t i = 0; i < got; ++i) mono.push_back(0.5f * (chunk[i * 2] + chunk[i * 2 + 1]));
            if (got < 8192 || mono.size() >= kMaxFrames) break;
        }
        if (!reader->error().empty()) {
            result.error = reader->error();
            return result;
        }
        analysis::BeatOptions beatOptions;
        beatOptions.forcedBpm = options.forcedBpm;
        edit.beats = analysis::trackBeats(mono, beatOptions);
        analysis::shiftDownbeat(edit.beats, options.downbeatShift);
        result.bpm = edit.beats.bpm;
        result.beatConfidence = edit.beats.confidence;
        if (edit.beats.beats.size() < 8) {
            result.notes.push_back("No steady beat was found in the music, so cuts follow an even 120 BPM pulse instead.");
        } else if (edit.beats.confidence < 0.3 && options.forcedBpm <= 0.0) {
            result.notes.push_back("The tempo of the music is uncertain. If cuts feel off the beat, enter the tempo by hand.");
        }
    }
    if (!report(0.95, "Cutting")) {
        result.error = "canceled";
        return result;
    }
    if (spotlight) {
        SpotlightOptions look;
        look.seed = edit.seed;
        look.frameRate = edit.frameRate;
        look.beats = edit.beats;
        look.musicLength = musicLength;
        look.studioCard = edit.studioCard;
        look.endCardSeconds = project.spotlight.endCardSeconds;
        SpotlightResult made = spotlightEdit(project.spotlight, sources, look);
        if (!made.error.empty()) {
            result.error = made.error;
            return result;
        }
        result.cut = std::move(made.cut);
        result.musicIn = made.musicIn;
        result.chapters = std::move(made.chapters);
        result.notes.insert(result.notes.end(), made.notes.begin(), made.notes.end());
        (void)report(1.0, "Done");
        return result;
    }
    AutoEditResult edited = autoEdit(sources, edit);
    if (!edited.error.empty()) {
        result.error = edited.error;
        return result;
    }
    result.cut = std::move(edited.cut);
    result.musicIn = edited.musicIn;
    result.notes.insert(result.notes.end(), edited.notes.begin(), edited.notes.end());
    (void)report(1.0, "Done");
    return result;
}

}  // namespace tbr::editor
