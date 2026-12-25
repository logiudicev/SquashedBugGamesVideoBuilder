// The editor: preview with playback, timeline, inspector and export.
#pragma once

#include "core/Preferences.hpp"
#include "core/TimelineView.hpp"
#include "app/Doctor.hpp"
#include "app/ExportQueue.hpp"
#include "app/FileBrowser.hpp"
#include "app/SoundPictures.hpp"
#include "app/SpeechModel.hpp"
#include "app/StudioApp.hpp"
#include "audio/AudioOutput.hpp"
#include "core/BrandConfig.hpp"
#include "analysis/HudDetect.hpp"
#include "core/EditSession.hpp"
#include "editor/AutoEditJob.hpp"
#include "editor/Transcriber.hpp"
#include "media/MediaInfo.hpp"
#include "render/PreviewSound.hpp"
#include "render/ProjectRenderer.hpp"
#include "render/ThumbnailMaker.hpp"

#include <SDL3/SDL_dialog.h>
#include <functional>
#include <cmath>
#include <algorithm>
#include <imgui.h>

#include <future>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>
#include <set>
#include <string>
#include <vector>

struct SDL_Window;

namespace tbr {

struct EditorFonts {
    ImFont* ui = nullptr;
    ImFont* bold = nullptr;
};

class Editor {
public:
    Editor(const StudioOptions& options, SDL_Window* window);
    ~Editor();

    /// Draws the whole interface for one frame. Sets `quit` when the program should close.
    void frame(const char* rendererName, bool& quit);
    /// A file was dropped on the window.
    void fileDropped(const std::string& path);
    /// Releases everything that lives on the GPU. Call before the GPU device shuts down.
    void releaseGpu();
    /// Starts playback (used by automated checks).
    void startPlayback() { autoPlay_ = true; }
    /// The user asked to close the window.
    void requestQuit() { wantQuit_ = true; }
    /// Something went wrong inside a frame that should never have: keep the
    /// work safe (an immediate backup), say so, and carry on.
    void recoverFromError(const std::string& what);
    /// The last run ended without closing (a crash): say so, and where its log is.
    void lastRunCrashed(const std::filesystem::path& log);

    /// How much larger or smaller than normal the user wants the interface (1 = normal).
    [[nodiscard]] float interfaceZoom() const { return interfaceZoom_; }
    /// True while the picture changes without the user doing anything
    /// (playback, an edit being built, an export running). Otherwise the
    /// window only needs redrawing when something is clicked or typed.
    /// Gaps in the preview's sound so far (see AudioOutput::underruns).
    [[nodiscard]] std::int64_t soundGaps() const { return audio_.underruns(); }
    [[nodiscard]] bool animating() const { return playing_ || markerPlaying_ || suggestion_ || hearing_ || download_ || autoEditWanted_ || choicesRemake_ || cardsRemake_ || spotlightRemake_ || autoEdit_.running.load() || exports_.busy() || thumbnailChanged_ || thumbnailRedraw_ || thumbnailWriter_.valid() || !thumbnailsToWrite_.empty(); }

    [[nodiscard]] const BrandConfig* brand() const { return brand_.ok() ? &*brand_.config : nullptr; }
    [[nodiscard]] std::string windowTitle() const;
    EditorFonts fonts;

private:
    enum class DialogKind { OpenProject, SaveProject, AddFootage, ChooseMusic, ExportFolder, RelinkFolder };
    void showDialog(DialogKind kind);

    /// Asks for one file or several of a kind and hands them to `then` (on
    /// the main thread, a moment later). Nothing happens if the user cancels.
    enum class PickKind { Audio, Picture, Font, ColorGrade, SpeechModel, Subtitles };
    using PickHandler = std::function<void(const std::vector<std::filesystem::path>&)>;
    void pickFiles(PickKind kind, bool many, PickHandler then);

    /// One question to the user about files. The desktop's own file window
    /// answers it when there is one; when that fails (or the user prefers),
    /// the built-in window does. Either way `then` gets the answer.
    struct FileAsk {
        FileBrowser::Mode mode = FileBrowser::Mode::OpenFile;
        std::string title;
        const SDL_DialogFileFilter* filters = nullptr;
        int filterCount = 0;
        std::string defaultName;  // for saving
        PickHandler then;
    };
    struct FileAnswer {
        int id = 0;
        std::vector<std::string> paths;
        bool failed = false;  // the desktop's file window could not be shown at all
        std::string why;
    };
    void askForFiles(FileAsk ask);
    void askInApp(const FileAsk& ask);
    static void filesCallback(void* userdata, const char* const* files, int filter);
    void handleDialogResults();

    void menuBar(const char* rendererName, bool& quit);
    void previewPanel();
    void timelinePanel();
    /// The cut shown, a list to show another, and new, rename and remove.
    void cutPicker();
    /// Shows another cut: the selection and the playhead belong to the one shown.
    void showCut(std::size_t index);
    void inspectorPanel();
    void exportPanel();
    void autoEditPanel();
    void brandPanel();
    void soundsSection();
    void soundInspector(const AudioClip& sound);
    void effectInspector(const SoundEffect& effect);
    /// How long a sound file is, in frames of this project; 0 if it cannot be read.
    [[nodiscard]] std::int64_t soundFileFrames(const std::filesystem::path& file);
    /// One row of the brand panel for a file: its name, Choose and Clear. True if it changed.
    /// `slot` says where in the profile the file lives.
    using BrandFileSlot = std::function<std::filesystem::path*(BrandConfig&)>;
    bool fileRow(const char* label, const BrandFileSlot& slot, PickKind kind);
    void startAutoEdit(bool newSeed, bool letGo = false);
    void finishAutoEdit();
    void checksWindow();
    void shortcutsWindow();
    void popups(bool& quit);
    void shortcuts();

    void clipInspector(const Clip& clip);
    void overlayInspector(const Overlay& overlay, bool words = true);
    void textCardsEditor(BrandConfig* brand, bool& changed, bool& remake);
    void openText(const std::string& id);  // a text clicked in the preview: opens where it is changed
    void projectInspector();

    void ensureRenderer();
    void updatePlayback();
    void loadSound(const RenderOptions& options);
    void play();
    void pause();
    void seek(std::int64_t frame);
    void addFootage(const std::string& path, bool appendClip);
    void openProject(const std::filesystem::path& file, bool checkAutosave);
    void saveOrAsk();
    void setMusicFile(const std::filesystem::path& file);
    void status(const std::string& message, bool isError = false);
    /// Looks for missing footage and music under `folders` and reports the outcome.
    void findMissingFiles(const std::vector<std::filesystem::path>& folders, bool quietWhenNothingMissing);
    [[nodiscard]] const media::MediaInfo* sourceInfo(const std::string& sourceId);
    [[nodiscard]] const OutputPreset& preset() const;
    [[nodiscard]] std::filesystem::path defaultExportFolder() const;

    StudioOptions options_;
    SDL_Window* window_;
    EditSession session_;
    BrandLoadResult brand_;        // what the project uses: the profile with the project's own values over it
    BrandLoadResult globalBrand_;  // the brand profile file, used by every project
    std::string brandApplied_;     // the project's own values brand_ was made with
    bool brandForProject_ = false; // the Brand panel edits this project's own values, not the profile
    bool brandScopeKnown_ = false; // brandForProject_ was set for the open project
    std::vector<Check> checks_;
    bool showChecks_ = false;
    bool showShortcuts_ = false;

    // Preview
    std::unique_ptr<CutRenderer> renderer_;
    std::uint64_t rendererRevision_ = 0;
    int rendererPreset_ = -1;
    std::string rendererCut_;     // the cut the preview renderer shows
    std::string cutNameEdit_;     // the name being typed in "Rename this cut"
    bool exportAllCuts_ = false;  // Export makes every cut, not only the one shown
    std::string previewError_;
    int presetIndex_ = 0;  // which output format the preview shows; set in the constructor
    // A second shape shown beside the preview, to compare framing and text.
    int comparePreset_ = -1;  // -1: none
    std::unique_ptr<CutRenderer> compareRenderer_;
    const CutRenderer* compareFor_ = nullptr;  // the preview renderer it was made beside
    int compareRendererPreset_ = -1;
    std::uint64_t compareRevision_ = 0;
    std::string compareError_;
    void ensureCompareRenderer();
    [[nodiscard]] RenderOptions previewOptions(const OutputPreset& shape, int longSide) const;
    bool showSafeArea_ = false;
    TimelineView timelineView_;                // zoom and scroll of the timeline strip
    std::int64_t timelineFollowedFrame_ = 0;   // where the playhead was when last drawn
    bool timelineDragging_ = false;
    /// What a press on the timeline strip is dragging.
    enum class TimelineDrag { Seek, OverlayMove, OverlayStart, OverlayEnd, ClipEnd, SoundMove, SoundEnd, EffectMove };
    TimelineDrag timelineDrag_ = TimelineDrag::Seek;
    std::string timelineDragId_;
    std::int64_t timelineDragStart_ = 0, timelineDragLength_ = 0;  // as they were when the drag began
    float timelineDragMouseX_ = 0.0f;
    double timelineDragFramesPerPixel_ = 1.0;
    float previewZoom_ = 1.0f;                 // 1 = the whole picture
    ImVec2 previewCenter_{0.5f, 0.5f};         // the part of the picture in the middle of the view
    float interfaceZoom_ = 1.0f;
    std::filesystem::path preferencesFile_;    // empty: nothing is remembered
    Preferences savedPreferences_;
    std::uint64_t lastPreferencesTicks_ = 0;
    [[nodiscard]] Preferences currentPreferences() const;
    void rememberPreferences();
    void setInterfaceZoom(float zoom) { interfaceZoom_ = std::clamp(std::round(zoom * 10.0f) / 10.0f, 0.7f, 2.0f); }
    std::int64_t frame_ = 0;
    std::int64_t totalFrames_ = 0;

    // Playback
    audio::AudioOutput audio_;
    PreviewSound sound_{audio_};  // after audio_: it plays through it
    bool soundReady_ = false;     // sound_ has this edit loaded
    bool soundClock_ = false;     // this playback follows the sound card's clock
    std::string audioProblem_;
    bool playing_ = false;
    std::int64_t playStartFrame_ = 0;
    std::uint64_t playStartTicks_ = 0;

    // Selection: a clip id, an overlay id, or "" for the project itself.
    std::string selectedClip_, selectedOverlay_;
    std::string selectedEffect_;  // a whoosh, impact or riser on the timeline
    float speedTop_ = 2.0f;       // the Inspector's Speed slider goes no higher; fixed for the length of a drag
    std::string selectedSound_;   // one of the user's own sounds on the timeline
    bool selectedEndCard_ = false;

    // Export
    ExportQueue exports_;
    std::vector<bool> exportPresets_;
    bool exportDraft_ = false;
    bool exportThumbnail_ = true;
    std::filesystem::path exportFolder_;

    // Automatic edit: runs on a worker thread; the result is applied on this one.
    struct AutoEditState {
        std::thread worker;
        std::atomic<bool> running{false}, done{false}, cancel{false};
        std::atomic<double> progress{0.0};
        std::mutex mutex;
        std::string stage;                  // guarded by mutex
        editor::AutoEditJobResult result;   // written by the worker, read after done
        std::uint64_t seed = 1;
        // What the edit was made from. Only a change to these makes it stale:
        // typing a song title while it builds must not throw the work away.
        std::vector<ProjectSource> sourcesAtStart;
        std::filesystem::path musicAtStart;
        std::vector<Clip> clipsAtStart;
        std::string cutId;  // the cut the edit is for
        ProjectMode modeAtStart = ProjectMode::Trailer;
        Spotlight spotlightAtStart;
        DevLog devlogAtStart;
        std::string hudExcept;  // the source the HUD is not looked for in
        analysis::HudSuggestion hud;                    // what the worker found, if it looked
        std::vector<std::filesystem::path> hudLooked;   // the captures it looked through
    };
    AutoEditState autoEdit_;
    SoundPictures soundPictures_;  // waveforms and beats for the timeline
    int autoProfile_ = 1;       // Trailer
    float autoLength_ = 0.0f;   // 0 = the profile's own length, kNoLimit = no limit
    int autoMask_ = 0;
    float autoBpm_ = 0.0f;
    int autoBarShift_ = 0;            // 0 to 3 beats
    std::vector<double> tempoTaps_;   // times of recent taps, in seconds
    bool autoStudioCard_ = true;
    bool autoNotice_ = true;
    bool autoHideHud_ = true;
    int autoTransitions_ = 1;           // 0 none to 3 lots
    int autoTransitionStyle_ = 0;       // a TransitionStyle
    std::uint32_t autoTransitionPick_ = defaultTransitionPick();
    float autoTransitionLength_ = 1.0f;
    bool autoTransitionSounds_ = true;
    bool autoTransitionAtDrop_ = true;
    double autoSongSeconds_ = -1.0;   // several songs: -1 share the video evenly, 0 each to its end, else seconds each
    bool autoFightsOnly_ = false;     // leave out running and standing about
    int autoCamera_ = 1;              // camera moves: 0 none, 1 some, 2 most shots
    int autoEffects_ = 1;             // shot effects: 0 none, 1 a few, 2 more
    int autoImpacts_ = 1;             // impact frames: 0 none, 1 a few, 2 more
    bool autoHook_ = true;            // teasers and loops open on the strongest moment
    std::string autoHookText_;        // words over the first two seconds
    int autoOpening_ = 0;             // 0 to 2: which of the strongest moments opens the edit
    std::vector<int> openingsQueued_; // openings still to be made as cuts of their own
    bool openingsMaking_ = false;     // "Make all three openings" is under way
    double autoDrop_ = -1.0;          // seconds into the music; below zero: found by the program
    std::int64_t autoDropFrame_ = -1; // where the last edit put the drop; -1 none or not known
    std::vector<std::filesystem::path> hudLookedIn_;  // captures already searched for a HUD
    std::string hudNote_;                             // what was hidden, for the screen
    bool choicesRemake_ = false;         // a setting changed that the automatic edit is made from
    std::uint64_t choicesChangedTicks_ = 0;
    EditChoices choicesShown_;  // what the controls above held when last compared with the project
    [[nodiscard]] EditChoices shownChoices() const;
    void clearSelection();  // nothing on the timeline is selected
    void undoOrRedo(bool redo);  // and nothing stays selected if the step shows another cut
    /// Why a changed setting did not remake the edit, and what will.
    [[nodiscard]] std::string heldMessage() const;
    void forgetProjectState();  // another project is coming: nothing of this one may linger
    void startNewProject();
    std::vector<std::string> autoNotes_;
    /// By source id: what the last automatic edit skipped as still or dark (shown in Mark footage).
    std::map<std::string, std::vector<std::pair<Time, Time>>> skipped_;
    bool autoEditWanted_ = false;  // footage or music arrived: build the edit without being asked
    [[nodiscard]] bool cutIsAutomatic() const;  // nothing on the timeline was placed or kept by hand
    double autoFoundBpm_ = 0.0;

    // Dialogs and messages
    std::mutex dialogMutex_;
    int nextAskId_ = 1;
    std::filesystem::path lastDialogFolder_;  // where the last file window was left
    /// Where a file window should open: where the last one was left, else the project's or footage's folder, else home.
    [[nodiscard]] std::filesystem::path dialogFolder() const;
    std::map<int, FileAsk> asks_;
    std::vector<FileAnswer> fileAnswers_;  // guarded by dialogMutex_
    FileBrowser fileBrowser_;
    bool builtInFiles_ = false;  // preference: never use the desktop's file window
    std::vector<std::filesystem::path> bundledFonts_;  // every font under assets/fonts, found on first use
    bool bundledFontsListed_ = false;
    std::vector<std::filesystem::path> bundledGrades_;  // every .cube under assets/luts, likewise
    bool bundledGradesListed_ = false;
    std::filesystem::path gradeChecked_;  // the grade file gradeError_ is about
    std::string gradeError_;
    bool brandChanged_ = false;   // edited in the Brand panel, not yet applied and saved
    std::string brandSaveError_;
    std::string statusText_;
    bool statusIsError_ = false;
    std::uint64_t statusTicks_ = 0;
    bool wantQuit_ = false, confirmQuit_ = false, quitAfterSave_ = false;
    // Opening or starting another project with changes not saved asks first.
    std::function<void()> afterDiscard_;  // what to do once the changes are saved or let go
    std::string discardWhat_;              // "open trailer.tbrproj", for the question
    std::function<void()> afterSave_;      // for the next Save as: what to do once it has saved
    void unlessUnsaved(std::string what, std::function<void()> action);
    /// Saves (asking where, for a new project), then runs `action`; nothing if canceled or failed.
    void saveThen(std::function<void()> action);
    std::vector<std::filesystem::path> recentProjects_;  // newest first
    void rememberRecent(const std::filesystem::path& file);
    void reopenLastProject();
    // A project never saved is backed up here, so a crash does not lose it.
    std::filesystem::path unsavedBackup_;
    std::filesystem::path crashLog_;  // the log of a run that crashed, to point out once
    bool offerUnsaved_ = false;  // at start: a backup was left behind; ask whether to recover it
    void dropUnsavedBackup();
    std::filesystem::path recoverFile_, recoverAutosave_;
    std::uint64_t lastAutosaveTicks_ = 0;
    bool layoutBuilt_ = false;
    bool autoPlay_ = false;
    bool rendererStale_ = false;  // the brand changed: the preview has to take it in
    bool showCards_ = false;   // the cards window: opening card, music credit, text cards, end card
    std::optional<std::filesystem::path> studioLogoSeen_;  // to notice a new studio logo
    std::string openCard_;     // the text whose place, time and look are open in the cards window
    bool openCardScroll_ = false;  // bring it into view once
    bool cardsRemake_ = false; // a card change the automatic edit has to be made again for
    void cardsWindow();
    void hideHudCheckbox();
    void lengthControls();
    void cameraControls(bool full);  // camera moves and shot effects
    void transitionControls(bool full);  // how many effects between shots, and which
    void saveBrandWhenChanged();
    /// Reads the brand profile file again and remakes what the project uses.
    void reloadBrandProfile();
    /// What the Brand panel edits: this project's brand, or the profile itself.
    BrandLoadResult& editedBrand() { return brandForProject_ ? brand_ : globalBrand_; }
    /// Makes brand_ from the profile and the project's own values.
    void remakeBrand();
    /// The thumbnails window: a set at a time with every picture shown, and one of them opened to change it.
    struct ThumbnailView {
        bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
        bool stale = true;        // the file is newer than the texture
        bool failed = false;
    };
    void thumbnailWindow();
    void thumbnailGrid(float em);
    void thumbnailEditor(float em);
    void thumbnailWork();                                      // every frame, open or not: finished sets, pictures to write
    void openThumbnails(const std::filesystem::path& folder);  // shows a finished set; empty: none
    void editThumbnail(int picture);                           // -1: back to all of them
    void commitThumbnail();                                    // keeps what was changed and has the picture written
    void writeThumbnail(std::size_t picture);
    void finishThumbnails();                                   // waits for every picture to be written
    bool showThumbnails_ = false;
    ThumbnailAlbum album_;
    std::vector<ThumbnailView> thumbnailViews_;                // one for each of the album's pictures
    std::vector<std::filesystem::path> thumbnailSets_;         // this project's, oldest first
    std::string thumbnailStem_;                                // which project they are of
    std::filesystem::path thumbnailMade_;                      // the newest set made in this run
    int thumbnailPlace_ = 0;
    int editedThumbnail_ = -1;
    bool thumbnailChanged_ = false;                            // since it was last kept
    bool thumbnailRedraw_ = false;
    Uint64 thumbnailChangedAt_ = 0;
    bgfx::TextureHandle editedTexture_ = BGFX_INVALID_HANDLE;
    graphics::ThumbnailHandles thumbnailHandles_;
    int thumbnailDrag_ = -1;
    std::vector<media::Image> momentPictures_;                 // smaller ones, to draw while editing
    std::vector<bgfx::TextureHandle> momentTextures_;
    std::vector<std::size_t> thumbnailsToWrite_;
    std::size_t thumbnailWriting_ = 0;
    std::future<std::string> thumbnailWriter_;
    bool showBrand_ = false;   // the simple screen: the brand settings as a window of their own
    bool fullEditor_ = false;  // false: the simple screen; true: timeline, inspector and the rest
    void makePanel();          // the simple screen's one panel: footage, the edit, export
    void exportBody();         // formats, the Export button and the list of exports
    std::map<std::string, media::ProbeResult> probes_;
    // Sources whose file is gone, for marking their clips; checked every few seconds.
    std::set<std::string> missingSources_;
    Uint64 missingCheckedTicks_ = 0;
    std::uint64_t missingCheckedRevision_ = 0;
    bool sourceMissing(const std::string& sourceId);

    // Character spotlight (SpotlightPanel.cpp)
    void modePicker();          // what the project makes: a trailer or a spotlight
    void spotlightSetup();      // the character, the moves and their clips, the rhythm
    void linksEditor();         // the end card's links: QR codes, or addresses in 9:16
    void moreCreditsEditor();   // what is written on screen about those songs
    void moreMusicEditor();     // songs that follow the first; the last loops
    void keepEndCardForSpotlight(float seconds);  // a spotlight's next build keeps this length
    void spotlightPanel();      // the full editor's window for the same
    void changeSpotlight(const Spotlight& spotlight, bool coalesce);
    [[nodiscard]] bool spotlightReady() const;  // not a spotlight, or one with a clip to show
    void openMarker(const std::string& moveId, const std::string& sourceId);
    void markerWindow();        // play a capture, mark a move's clip with I and O
    // Marks on footage: parts never to use, parts that must be in the edit.
    [[nodiscard]] bool footageMarking() const { return markerMove_ == kFootageMarker; }
    static constexpr const char* kFootageMarker = "@footage";
    void footageMarksButton(const std::string& sourceId);  // opens the marking window on that capture
    void footageMarksList(const ProjectSource& source);
    void footageAreas(const ProjectSource& source, const media::MediaInfo& info, ImVec2 min, ImVec2 size);  // drawn over the picture    // the capture's marks, each with Remove
    void footageMarksSummary();                            // "2 parts never used, 1 must be used", on the same line
    bool spotlightRemake_ = false;  // the spotlight changed: make it again once typing stops
    bool showMarker_ = false, markerFocused_ = false, markerPlaying_ = false;
    std::string markerMove_, markerSource_;
    std::optional<Time> markIn_, markOut_, markerSeekTo_;
    Project markerProject_;     // the capture alone, for the marking window's renderer
    std::unique_ptr<CutRenderer> markerRenderer_;
    std::string markerRendererSource_, markerError_;
    ProjectSource markerShownSource_;
    bool markerShownFootage_ = false;   // the renderer shows the whole capture, uncropped (footage marking)
    bool markerDrawAreas_ = false;      // dragging on the picture marks an area that is not action
    bool areaDragging_ = false;
    double areaDragX_ = 0, areaDragY_ = 0;  // where the drag began, as fractions of the capture
    std::int64_t markerFrame_ = 0, markerTotal_ = 0, markerPlayFrom_ = 0, markerQueued_ = 0;
    std::vector<float> markerMix_;
    std::uint64_t markerPlayTicks_ = 0;
    void stopMarkerPlayback();

    // Dev log (DevLogPanel.cpp)
    void devlogSetup();         // the recording, chapters, hook, cut-aways and polish
    void devlogPanel();         // the full editor's window for the same
    void changeDevLog(const DevLog& devlog, bool coalesce);
    void openDevLogMarker();    // the marking window on the recording: C adds a chapter, I and O mark the hook
    void startChapterSuggestion();
    void finishChapterSuggestion();
    [[nodiscard]] bool devlogMarking() const { return markerMove_ == kDevLogMarker; }
    static constexpr const char* kDevLogMarker = "@devlog";
    struct ChapterSuggestion {
        std::thread worker;
        std::atomic<bool> done{false};
        std::vector<DevLogChapter> chapters;
        std::string error;
        ~ChapterSuggestion() {
            if (worker.joinable()) worker.join();
        }
    };
    std::unique_ptr<ChapterSuggestion> suggestion_;

    // Captions: the speech model (downloaded once or chosen), hearing the
    // recording's words on a worker thread, and fixing them by hand.
    void captionsSection(DevLog& log);
    void wordEditor(DevLog& log);
    void startHearing();
    void finishCaptionJobs();
    struct Hearing {
        std::thread worker;
        std::atomic<bool> done{false}, cancel{false};
        std::atomic<double> progress{0.0};
        std::filesystem::path file;
        editor::Transcript result;
        ~Hearing() {
            cancel = true;
            if (worker.joinable()) worker.join();
        }
    };
    struct Download {
        std::thread worker;
        std::atomic<bool> done{false};
        ModelDownload state;
        std::string error;
        ~Download() {
            state.cancel = true;
            if (worker.joinable()) worker.join();
        }
    };
    std::unique_ptr<Hearing> hearing_;
    std::unique_ptr<Download> download_;
    std::filesystem::path speechModel_;  // chosen by the user; empty: the downloaded one
    std::vector<SavedAreas> savedAreas_;  // named sets of areas that are not action, for every project
    std::string savedAreasName_;          // typed in the "Save these areas as" popup
    void ignoreAreasInspector(const ProjectSource& source);
    bool editingWords_ = false;
    std::vector<std::string> phraseTexts_;  // the word editor's fields, one per phrase
    std::uint64_t phraseTextsFor_ = 0;
    int newChapter_ = -1;           // the chapter just added with C, whose title is typed next
    bool focusChapterTitle_ = false;
};

}  // namespace tbr
