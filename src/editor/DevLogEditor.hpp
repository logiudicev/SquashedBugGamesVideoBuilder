// The dev log builder: turns a narrated recording into an edited episode.
//
// The episode opens on a hook (the liveliest few seconds, or the stretch
// marked by hand), then the title card with the episode's name, then the
// recording from its start. The voice is the main sound throughout and stays
// in step with the picture: every stretch of the recording is placed as a
// picture clip and a sound clip with the same in-point, start and length.
//
// Polish, each of which can be turned off:
//  - pauses longer than the set length are cut out (jump cuts), keeping a
//    little room around every word so none is clipped;
//  - zoom punches of 10 to 15 percent, at most one every eight seconds, on
//    the recording only (never on a cut-away or a card);
//  - gameplay cut-aways over the voice, the liveliest stretches of the other
//    videos as the footage analysis rates them;
//  - a chapter card at each chapter, a thin progress bar marked at the
//    chapters, and the episode's name as a lower third;
//  - the music bed (mixed under the voice by the renderer).
// With everything off the result is the recording as it was, plus only the
// cards left on. The same seed always gives the same edit.
#pragma once

#include "core/Project.hpp"
#include "editor/AutoEditor.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace tbr::editor {

/// How loud the recording is, every 10 ms, in decibels (RMS, 0 = full scale).
struct VoiceLevels {
    static constexpr double kStep = 0.01;  ///< Seconds per value.
    std::vector<float> db;
    [[nodiscard]] Time length() const { return Time::fromSecondsRounded(static_cast<double>(db.size()) * kStep); }
};

/// Reads a file's sound and measures it. `progress` gets 0 to 1 and may return
/// false to cancel. Returns an error message, or empty on success.
[[nodiscard]] std::string measureVoice(const std::filesystem::path& file, VoiceLevels& levels,
                                       const std::function<bool(double)>& progress = {});

struct TimeSpan {
    Time in{}, out{};
    [[nodiscard]] Time length() const { return out - in; }
    bool operator==(const TimeSpan&) const = default;
};

/// The stretches of the recording to keep: speech, with any pause longer than
/// `silenceSeconds` cut down so that what remains of it is shorter than that.
/// Every kept stretch has a little room before and after its words. A
/// recording with no clear difference between speech and quiet is kept whole.
[[nodiscard]] std::vector<TimeSpan> findSpeech(const VoiceLevels& levels, double silenceSeconds);

/// Chapters proposed at long pauses (1.2 s or more), at least `minimumGap`
/// apart and not in the first `minimumGap`; titled "Part 2", "Part 3"...
/// The first chapter (at 0) is not included.
[[nodiscard]] std::vector<DevLogChapter> suggestChapters(const VoiceLevels& levels, Time minimumGap = Time::fromSeconds(45));

/// The liveliest three to five seconds of speech, starting and ending in a pause.
[[nodiscard]] TimeSpan suggestHook(const VoiceLevels& levels, const std::vector<TimeSpan>& speech);

struct DevLogOptions {
    std::uint64_t seed = 1;
    Rate frameRate = rates::fps60;
    std::filesystem::path recordingFile;  ///< The recording's file, for its voice.
    bool studioCard = false;
};

struct DevLogResult {
    Cut cut;                        ///< Valid when `error` is empty.
    std::vector<Chapter> chapters;  ///< On the timeline, for the description and the progress bar.
    std::vector<DevLogChapter> usedChapters;  ///< In the recording's time, after snapping to pauses.
    TimeSpan hook;                  ///< The hook used, in the recording's time; empty when off.
    std::string error;
    std::vector<std::string> notes;
};

/// `recording` is the narrated video (its analysis may be null); `cutaways`
/// are the gameplay videos to cut away to (those without an analysis are not used).
[[nodiscard]] DevLogResult devlogEdit(const DevLog& devlog, const VoiceLevels& levels, const AutoEditSource& recording,
                                      const std::vector<AutoEditSource>& cutaways, const DevLogOptions& options);

}  // namespace tbr::editor
