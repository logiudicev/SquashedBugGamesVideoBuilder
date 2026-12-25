// The project being edited, with undo, redo, saving and autosave, and the
// editing operations the interface offers.
//
// The timeline is "magnetic": clips sit end to end with no gaps, so removing,
// trimming or reordering a clip closes or opens the space automatically and
// the edit can never be left in an invalid state.
#pragma once

#include "core/Project.hpp"
#include "core/Relink.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tbr {

class EditSession {
public:
    EditSession();

    // --- file ---------------------------------------------------------------
    void newProject();
    /// Returns an error message, or nothing on success.
    [[nodiscard]] std::optional<std::string> open(const std::filesystem::path& file);
    /// Opens the automatic backup of `file` as unsaved changes to `file`:
    /// saving writes to `file`, and until then the session counts as modified.
    [[nodiscard]] std::optional<std::string> openRecovered(const std::filesystem::path& file,
                                                           const std::filesystem::path& autosave);
    [[nodiscard]] std::optional<std::string> save();
    [[nodiscard]] std::optional<std::string> saveAs(const std::filesystem::path& file);
    /// Writes "<file>.autosave" if there are unsaved changes since the last
    /// autosave. Does nothing for a project that has never been saved.
    [[nodiscard]] std::optional<std::string> autosave();
    /// Removes the automatic backup beside the project file: the changes it
    /// holds were let go on purpose, and must not be offered again.
    void discardAutosave();
    /// For a project that has never been saved (no file yet): writes it to
    /// `backup` if it has changed since the last backup, so a crash does not
    /// lose it. Does nothing for a project with a file (autosave() covers it).
    [[nodiscard]] std::optional<std::string> backupUnsaved(const std::filesystem::path& backup);
    /// Opens such a backup as a project that has not been saved: no file
    /// name, and counted as modified until it is saved.
    [[nodiscard]] std::optional<std::string> openUnsaved(const std::filesystem::path& backup);
    /// The autosave file beside `file`, if one exists and is newer than it.
    [[nodiscard]] static std::optional<std::filesystem::path> newerAutosave(const std::filesystem::path& file);

    [[nodiscard]] const std::filesystem::path& file() const { return file_; }
    [[nodiscard]] bool modified() const { return revision_ != savedRevision_; }
    /// Changes whenever the project changes; use it to know when to redraw.
    [[nodiscard]] std::uint64_t revision() const { return revision_; }

    // --- reading ------------------------------------------------------------
    [[nodiscard]] const Project& project() const { return project_; }
    /// The cut being edited. A project always has at least one.
    [[nodiscard]] const Cut& cut() const { return project_.cuts[cutIndex_]; }
    [[nodiscard]] std::size_t cutIndex() const { return cutIndex_; }
    /// Shows another cut. Not an undo step and not a change to the project.
    void selectCut(std::size_t index);
    /// Adds a cut and shows it: a copy of the one shown, or an empty one that
    /// starts as the same kind of edit. `kind` and `seconds` (when >= 0) set
    /// the kind and length of edit it will be. Returns its id, or "" when the
    /// project already has kMaxCuts.
    std::string addCut(const std::string& name, bool copyShown, int kind = -1, double seconds = -1.0);
    bool renameCut(std::size_t index, const std::string& name);
    /// Removes a cut; the last one stays.
    bool removeCut(std::size_t index);

    // --- undo ---------------------------------------------------------------
    [[nodiscard]] bool canUndo() const { return !undo_.empty(); }
    [[nodiscard]] bool canRedo() const { return !redo_.empty(); }
    /// What the next undo or redo would revert, for the menu ("Undo Trim clip").
    [[nodiscard]] std::string undoLabel() const { return undo_.empty() ? std::string{} : undo_.back().label; }
    [[nodiscard]] std::string redoLabel() const { return redo_.empty() ? std::string{} : redo_.back().label; }
    void undo();
    void redo();
    /// The mouse was let go or the typing ended: the next change is a step of its own.
    void endGesture() { lastCoalescable_ = false; }

    // --- editing --------------------------------------------------------------
    // Every operation is one undo step. Operations given an id that does not
    // exist, or values that would be invalid, change nothing and return false.
    //
    // `coalesce` joins the change with the previous one when both have the
    // same label and are about the same item, until endGesture(), so dragging
    // a slider is one undo step, not hundreds.

    /// Adds a capture file and returns its source id. A file that is already
    /// in the project returns the existing id without changing anything.
    std::string addSource(const std::filesystem::path& file);
    bool setSourceOptions(const std::string& sourceId, bool pixelArt, double hudCrop, bool coalesce = false);
    /// Sets the edge trim of one capture, or of every capture when `sourceId` is empty.
    bool setSourceTrim(const std::string& sourceId, const EdgeTrim& trim, bool coalesce = false);
    /// Looks under `folders` for footage and music that no longer exist where
    /// the project says, and re-points the project at what it finds. One undo step.
    RelinkResult relink(const std::vector<std::filesystem::path>& folders);
    /// Sets the areas to blur out on one capture, or on all when `sourceId` is empty.
    bool setSourceCovers(const std::string& sourceId, const std::vector<CoverRect>& covers, bool coalesce = false);
    /// Sets the areas that are not action on one capture, or on all when `sourceId` is empty.
    bool setSourceIgnore(const std::string& sourceId, const std::vector<CoverRect>& areas);
    /// This project's own brand values (see Project::brandOverrides); "" for none.
    bool setBrandOverrides(const std::string& overrides);
    /// Replaces a capture's never-use and must-use marks (kept in time order).
    bool setSourceMarks(const std::string& sourceId, std::vector<SourceMark> marks);

    /// Adds a clip at the end of the cut and returns its id.
    std::string appendClip(const std::string& sourceId, Time sourceIn, std::int64_t durationFrames);
    bool removeClip(const std::string& clipId);
    /// Moves a clip to position `newIndex` in the order (0 is first).
    bool moveClip(const std::string& clipId, std::size_t newIndex);
    /// Sets where in the source the clip starts and how long it lasts.
    bool trimClip(const std::string& clipId, Time sourceIn, std::int64_t durationFrames, bool coalesce = false);
    bool setClipFraming(const std::string& clipId, AspectClass aspect, const Framing& framing, bool coalesce = false);
    bool setClipAudio(const std::string& clipId, double gainDb, bool muted, bool coalesce = false);
    bool setClipSpeed(const std::string& clipId, double speed, bool coalesce = false);
    bool setClipLocked(const std::string& clipId, bool locked);
    /// Hands every shot of the cut back to the automatic edit: none is locked,
    /// and the cut no longer counts as changed by hand. The shots stay as
    /// they are until the edit is made again. False if there was nothing to hand back.
    bool releaseClips();
    /// Sets the clip's speed ramp. A ramped clip's own sound is muted, since it cannot follow the picture.
    bool setClipRamp(const std::string& clipId, const SpeedRamp& ramp, bool coalesce = false);
    /// A freeze on a hit inside the clip; `impact.enabled` false takes it away.
    bool setClipImpact(const std::string& clipId, const ImpactFrame& impact, bool coalesce = false);
    /// What the camera does during the shot, and the effect laid over it.
    bool setClipCamera(const std::string& clipId, const Camera& camera, bool coalesce = false);
    bool setClipLook(const std::string& clipId, const ShotLook& look, bool coalesce = false);
    /// Sets how the clip arrives. `frames` 0 or less: the type's usual length.
    /// The length is shortened to fit both shots. `coalesce` merges a run of
    /// changes (dragging the length) into one undo step.
    bool setClipTransition(const std::string& clipId, TransitionType type, std::int64_t frames = 0, bool coalesce = false);

    /// Adds a text overlay and returns its id. Where another text already
    /// stands at that time it goes to a free row: bottom, top, then the middle.
    std::string addTextOverlay(const std::string& text, std::int64_t timelineFrame, std::int64_t durationFrames);

    // The text cards of the brand profile, by their place in its list, as
    // they stand in this cut. The automatic edit places them; these change
    // them directly, whether or not the edit may be made again.

    /// The id text card `index` has in a cut.
    [[nodiscard]] static std::string textCardId(std::size_t index);
    /// Puts card `index` in the widest stretch without a text, from a cut
    /// where one is near. `own`: a new edit keeps it there; otherwise a new
    /// edit places it itself. Returns its id, or nothing when it is there already.
    std::string placeTextCard(std::size_t index, const std::string& text, bool own = true);
    /// New words for card `index`. The automatic edit may still move it.
    /// False when it is not in this cut, or `text` is empty.
    bool setTextCardWords(std::size_t index, const std::string& text);
    /// Takes card `index` out and moves the later ones up in the numbering.
    bool removeTextCard(std::size_t index);
    /// Puts a picture file on screen for a while. Returns its id.
    std::string addPictureOverlay(const std::filesystem::path& file, std::int64_t timelineFrame, std::int64_t durationFrames);
    /// Places a sound file on the timeline. Returns its id, or nothing if the list is full.
    std::string addAudioClip(const std::filesystem::path& file, std::int64_t timelineFrame, std::int64_t durationFrames);
    bool updateAudioClip(const AudioClip& clip, bool coalesce = false);  ///< Matched by id.
    bool removeAudioClip(const std::string& clipId);
    /// Places a whoosh, impact or riser by hand. It is locked, so re-rolling
    /// the automatic edit keeps it. Returns its id.
    std::string addSoundEffect(SfxKind kind, std::int64_t timelineFrame);
    /// Matched by id. An effect changed by hand becomes locked unless the
    /// change itself unlocks it.
    bool updateSoundEffect(const SoundEffect& effect, bool coalesce = false);
    bool removeSoundEffect(const std::string& effectId);
    bool updateOverlay(const Overlay& overlay, bool coalesce = false);  ///< Matched by id.
    bool removeOverlay(const std::string& overlayId);

    /// Replaces the current cut with an automatically made one, and sets where
    /// the music starts and the seed that made it. One undo step.
    bool applyAutoEdit(const Cut& cut, Time musicIn, std::uint64_t seed, const std::vector<MusicPiece>& musicPlan);

    bool setEndCard(const EndCard& endCard, bool coalesce = false);
    bool setMusic(const std::filesystem::path& file, double gainDb, Time musicIn, bool coalesce = false);
    /// Overall levels for the game's sound and the trailer effects, in dB (-96 to 24).
    /// Adds one of the user's own recordings as an effect sound of that kind.
    /// False if it is already there or the list is full.
    bool addSound(SfxKind kind, const std::filesystem::path& file);
    bool removeSound(std::size_t index);
    bool setMix(double gameSoundGainDb, double effectsGainDb, bool coalesce = false);
    /// Whether only the blows of the captures' own sound are brought out.
    bool setGameHitsOnly(bool hitsOnly);
    /// Overall level of the user's own sounds on the timeline.
    bool setSoundsGain(double gainDb, bool coalesce = false);
    /// Which parts of the sound track are silenced.
    bool setMuted(const MixMutes& muted);
    bool setMusicCredit(const MusicCredit& credit, bool coalesce = false);
    /// The credit of song `track`: 0 the first, 1 the first of Project::moreMusic, ...
    bool setSongCredit(std::size_t track, const MusicCredit& credit, bool coalesce = false);
    /// The songs after the first; the last loops. Clears the music plan (the next automatic edit makes a new one).
    bool setMoreMusic(const std::vector<std::filesystem::path>& files);
    bool setDevLog(const DevLog& devlog, bool coalesce = false);
    bool setThumbnailWords(const std::string& words, bool coalesce);
    bool setClickbaitWords(const std::string& words, bool coalesce);
    bool setMusicCrossfade(double seconds, bool coalesce = false);
    /// Hides a HUD that was found automatically: every capture without a
    /// trim or blur patch of its own gets these. One undo step. Returns how
    /// many captures changed.
    /// `except` names a source left alone (a dev log's recording, which is no game).
    int applyHudFix(const EdgeTrim& trim, const std::vector<CoverRect>& covers, const std::string& except = {});
    /// Removes every trim and blur patch, as one undo step.
    bool clearHudFix();
    /// How the automatic edit is made (kind, length, tempo...). Refuses values out of range.
    bool setEditChoices(const EditChoices& choices, bool coalesce = false);
    bool setName(const std::string& name);
    /// What kind of video the project makes: a trailer, a spotlight, a dev log.
    bool setMode(ProjectMode mode);
    /// The spotlight's character, moves and options. Refuses anything invalid
    /// (a clip of a video not in the project, a clip that ends before it starts...).
    bool setSpotlight(const Spotlight& spotlight, bool coalesce = false);
    /// The web addresses for QR codes and the end card.
    bool setLinks(const std::vector<Link>& links, bool coalesce = false);

private:
    struct Snapshot {
        std::string label;
        Project project;
        std::size_t cutIndex;
    };

    /// Records the current state for undo, unless coalescing with the last step.
    /// Puts the user's own overlays and sound effects into a newly made cut, fitted to its length.
    /// `oldBody`, `oldTotal`: how long the shots and the whole video were before the new edit, so that what was on the
    /// end card, or reached to the very end, still does.
    static void keepOwn(Cut& cut, const std::vector<Overlay>& overlays, const std::vector<SoundEffect>& effects, std::int64_t oldBody,
                        std::int64_t oldTotal);
    void begin(const std::string& label, bool coalesce, const std::string& item = {});
    /// Moves what is attached to the shots (sounds, texts, chapters, a dev
    /// log's voice) with them after the clips of the cut were changed.
    /// `before` is the cut as it was. Called between begin() and commit().
    void carryAlong(const Cut& before, bool reordered);
    /// The cut as it was when the running gesture began (after begin()).
    const Cut& cutBeforeGesture() const { return undo_.back().project.cuts[cutIndex_]; }
    /// Gives the shot starting at clip `index` the sound its transition has, in place of the old one's.
    void soundForTransition(std::size_t index);
    void keepAsOwn(Clip& clip);
    /// Re-packs the clips end to end, checks the result and bumps the revision.
    /// If the project became invalid, restores the previous state and returns false.
    bool commit();
    Cut& editCut() { return project_.cuts[cutIndex_]; }
    Clip* findClip(const std::string& id);
    std::string freshId(const char* prefix) const;
    void reset(Project project, std::filesystem::path file);

    Project project_;
    std::size_t cutIndex_ = 0;
    std::filesystem::path file_;
    std::vector<Snapshot> undo_, redo_;
    Project beforeJoined_;   ///< State before a coalesced change, to restore if it is refused.
    bool joined_ = false;
    bool lastCoalescable_ = false;
    std::string lastItem_;   ///< What the last change was about, with lastCoalescable_.
    std::uint64_t revision_ = 1, savedRevision_ = 1, autosavedRevision_ = 1;
};

}  // namespace tbr
