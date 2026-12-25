# TBR Trailer Studio: requirements and design decisions

Project: automated promo and trailer studio for **Titans: Blood Rage** (Squashed Bug Games).

This document is the agreed target. It restates the original brief, records every place
where the brief was changed and why, and lists the questions that are still open. When
code and this document disagree, one of them is a bug.

- [1. Purpose and scope](#1-purpose-and-scope)
- [2. What "looks professional" means here](#2-what-looks-professional-means-here)
- [3. Technology stack](#3-technology-stack)
- [4. Changes made to the original brief](#4-changes-made-to-the-original-brief)
- [5. Architecture](#5-architecture)
- [6. Functional requirements](#6-functional-requirements)
- [7. Quality requirements](#7-quality-requirements)
- [8. Out of scope for version 1](#8-out-of-scope-for-version-1)
- [9. Milestones](#9-milestones)
- [10. Open questions](#10-open-questions)

## 1. Purpose and scope

A standalone desktop program for Windows, macOS and Linux. You give it raw gameplay
captures, a music track and a brand profile. It analyzes the footage and the music,
proposes a beat-synced edit, lets you adjust anything you disagree with, and exports
finished masters for every common aspect ratio, at up to 4K, with mixed and mastered sound.

It is not a general video editor. It does one job: short promotional videos for one
game, repeatedly, with a consistent look, in minutes instead of days.

The same program runs with a window (the editor) or without one (`tbr_studio --project
trailer.tbrproj --export-all`), so a finished project can be re-exported by a script.

## 2. What "looks professional" means here

"Make it look pro" has to be testable, so it is broken down into rules the program
enforces. Each one is something an experienced trailer editor does by hand.

| Rule | How the program enforces it |
| --- | --- |
| Cuts land on the music | Every cut is placed on a detected beat, to the frame. You can move a cut; it snaps to beats unless you hold a modifier. |
| Cut on action, not on nothing | Clips start just before a peak of on-screen activity and never include pause menus, loading screens or fades. |
| Pacing has a shape | Edits follow a pacing profile (hook, build, peak, end card), not a constant rhythm. Shot length shortens as the music's energy rises. |
| No repeated or near-identical shots | The editor never uses overlapping source ranges twice and spreads shots across source files. |
| Transitions are rare and motivated | Hard cuts are the default. Whip pans, glitches and flashes are reserved for section changes and are limited per video. |
| Motion is eased | Text, logos and camera moves use easing curves and sub-pixel positions. Nothing moves linearly or jumps by whole pixels. |
| Type is restrained | Two typefaces, a fixed size scale, brand colors only, consistent margins inside the title-safe area of each format. |
| One color grade | The whole video shares one look (LUT, contrast, optional grain and vignette), so clips from different sessions match. |
| Pixel art stays sharp | Sources flagged as pixel art are scaled with an integer-aware filter, never blurred by plain bilinear scaling. |
| Blacks are black | Color range and matrix are converted explicitly and written into the output file's tags. |
| No banding | 16-bit float compositing, with dithering when reducing to 8-bit for the encoder. |
| Sound is finished | Music ducks under impacts, transitions have sound, the mix is loudness-normalized and true-peak limited. |
| It ends properly | The end card holds over the music's tail; music fades or ends on a bar line, never mid-phrase. |
| Nothing is cut off by the app | Text is kept out of each platform's interface overlay zones. |
| The file is clean | Constant frame rate, correct color tags, audio and video the same length to the sample, "fast start" for web playback. |

## 3. Technology stack

All dependencies are free, open source, and fetched by vcpkg from `vcpkg.json`.
Versions are pinned by the manifest's baseline so every machine builds the same code.

| Area | Choice | License | Role |
| --- | --- | --- | --- |
| Language | C++20 | | |
| Build | CMake 3.25 or newer, presets, Ninja | | One build description for all three systems and for CLion |
| Packages | vcpkg, manifest mode | MIT | Third-party libraries, pinned |
| Decode, encode, containers | FFmpeg (libavformat, libavcodec, libswscale, libswresample) | LGPL 2.1+ | Reading every capture format; writing MP4 and MOV |
| H.264 software encoder | x264, through FFmpeg | GPL 2+ | Best quality per bit for masters. See the license note below |
| GPU rendering | bgfx | BSD 2-clause | Compositing and effects on Metal, Direct3D, Vulkan or OpenGL from one shader source |
| Window, input | SDL3 | zlib | Window, events, clipboard, file dialogs |
| Interface | Dear ImGui (docking), ImPlot | MIT | Editor panels, timeline, waveforms |
| Fonts | FreeType + HarfBuzz | FTL, MIT | Glyph rasterizing at exact output size; kerning and shaping |
| FFT | KissFFT | BSD 3-clause | Spectral analysis for beat detection |
| Loudness | libebur128 | MIT | ITU-R BS.1770 loudness and true-peak measurement |
| Speech | whisper.cpp + ggml | MIT | Dev log captions: words and their times, heard on the user's computer |
| Audio output | miniaudio | MIT-0 | Preview playback only |
| Data files | nlohmann-json | MIT | Brand profile, projects, analysis cache |
| Compression | zlib | zlib | The small footage pictures kept so a mask change re-scores without decoding |
| Command line | CLI11 | BSD 3-clause | |
| Tests | Catch2 | BSL 1.0 | |

**License note on x264.** Linking x264 makes the built *program* GPL. That matters only
if the program itself is distributed to others: then its source must be offered too.
It places no condition whatsoever on the videos the program produces. For an in-house
tool this is the normal choice. To build without it, see the README; exports then use
the GPU vendor's hardware encoder.

**Why bgfx and not the alternatives.** Effects need real shaders on three systems.
bgfx compiles one shader source for Metal, Direct3D, Vulkan and OpenGL at build time,
and it renders to offscreen targets of any size, which is what makes 4K export
independent of the monitor. SDL3's own GPU interface was the other candidate; it is
younger and its shader toolchain is less settled. Plain OpenGL is deprecated on macOS.

## 4. Changes made to the original brief

Each of these is a deliberate departure from the first draft of the specification.

1. **Time unit: 1/705,600,000 s instead of 1/60,000 s.** One 48 kHz audio sample is
   1.25 ticks of 1/60,000 s, so that unit cannot place audio exactly, which defeats
   its purpose. The replacement divides evenly into 24, 25, 30, 50, 60 and 120 fps,
   their NTSC variants (23.976, 29.97, 59.94) and 44.1 and 48 kHz sample periods.
   Implemented and tested in `src/core/Time.hpp`.

2. **msdfgen removed; HarfBuzz added.** Distance-field fonts solve real-time scaling
   in games. An offline renderer knows the exact output size, so glyphs are
   rasterized by FreeType at that size, with outlines made by FreeType's stroker.
   That is sharper than a distance field at 4K. HarfBuzz adds correct kerning,
   which is the visible difference between amateur and professional title text.

3. **libebur128 added.** Loudness measurement follows a published standard with
   gating and filter details that are easy to get subtly wrong. The limiter is ours;
   the measurement is the reference implementation.

4. **miniaudio only plays previews.** Mixing is our own code and is identical for
   preview and export, so what you hear is what is written to the file.

5. **Software decoding first; hardware decoding later, if needed.** Export is not
   real-time, and modern CPUs decode 4K H.264 faster than real time. Zero-copy
   hardware decoding into bgfx textures needs separate code for each of four
   vendor interfaces. It is deferred until measurements show decoding is the
   bottleneck. Hardware *encoding* is supported as a faster, lower-quality option.

6. **x264 is the default encoder for masters.** Every platform re-encodes what you
   upload, so the upload should be as clean as is practical. Hardware encoders are
   fast but need more bits for the same quality and are not bit-reproducible.

7. **Frame-difference motion analysis first, not optical flow.** True optical flow
   would add OpenCV, a very large dependency. Masked frame differencing on a
   coarse grid finds "where the action is" well enough to score clips and steer
   a crop. If it proves too crude, the next step is the motion vectors the H.264
   decoder already computes, which cost nothing extra.

8. **Output frame rate is a project setting, default 60 fps**, not hard-wired. Sources
   are conformed by picking the nearest source frame; frames are never blended,
   because blending smears pixel art.

   A consequence to be aware of: a 59.94 fps capture on a 60 fps timeline repeats
   one frame every 16.7 seconds. The project renderer removes this for clips by treating
   sources within 0.2 % of the project rate as being at the project rate (one
   source frame per output frame; the sound is left at its own speed, which
   puts it 1 ms out per second of clip, far below what can be noticed in
   clips a few seconds long). This is implemented in the project renderer.

9. **"Headless" means no visible window, not no graphics session.** Batch export
   uses a hidden window. Rendering on a server with no display or GPU at all is
   possible later (OpenGL through EGL) but is not a version 1 goal. See question 12.

10. **Platform safe zones are data, not code.** The overlay areas of TikTok, Reels and
    Shorts change when those apps change. They live in a JSON file with the date
    each was last checked.

11. **The editor is for reviewing and adjusting, not for cutting by hand.** The aim
    is a finished video with the least effort, so the work goes into the automatic
    editor choosing and timing shots well. The interface is deliberately small: a
    magnetic timeline, an inspector, one export button. Hand-cutting features
    (free clip placement, edge dragging, several video tracks) are left out unless
    the automatic results turn out to need them.

12. **Requirements the first draft did not mention, now added:** undo and redo;
    autosave and crash-safe project files; relinking moved media; an analysis cache;
    per-format text layouts; multiple cuts per project; an export report; poster
    frames; a deterministic random generator that gives the same edit on every
    system; a system-check command. Details are in section 6.

## 5. Architecture

```
 gameplay captures ─┐
 music, sound bank ─┼─► (1) INGEST & ANALYSIS ──► clip scores, action position,
 brand profile ─────┘       proxies, cache         beat grid, song sections
                                                         │
                                                         ▼
 editor window ◄──────► (2) EDIT MODEL ◄──────── (3) AUTO-EDITOR
 timeline, preview,         the project file         seed + pacing profile
 pin, re-roll, undo         (single source           + locks ─► proposed edit
                            of truth)
                                 │
                                 ▼
                      (4) RENDERER  one code path for preview and export
                          video: GPU compositor, offscreen, any size
                          audio: offline mixer, sample-exact
                                 │
                                 ▼
                      (5) ENCODE & VERIFY ──► 16:9, 9:16, 1:1, 4:5 masters
                                              + report (settings, seed, loudness)
```

Principles that keep the fine details right:

- **The project file is the single source of truth.** The auto-editor writes to it;
  the interface edits it; the renderer reads it. Nothing is rendered from hidden state.
- **One render path.** Preview and export run the same compositor and the same
  mixer, at different sizes. All layout is in units relative to the frame, never
  in pixels, so a preview at 960x540 and an export at 3840x2160 differ only in
  sharpness.
- **Resolution independence.** Rendering goes to offscreen targets. A "full-quality
  frame" command renders the current frame at export size so it can be inspected
  at 100 % zoom on any monitor.
- **Time is integer.** Positions and durations are whole ticks. Floating-point seconds
  exist only at the edges (display, third-party interfaces).
- **Determinism.** Same project, same seed, same build: same edit, on every system.
  The random generator and every distribution are our own code, because the
  standard library's distributions give different results on different compilers.
- **Bounded memory.** Decoded frames flow through fixed-size pools. Hours of 4K
  footage must never be held in memory.
- **Analysis is cached.** Results are stored per source file, keyed by a content
  fingerprint, so reopening a project is instant. The small pictures the
  analysis judges are kept too, so a change of masks only re-scores them.

Source layout:

```
src/core/       time, project model, brand profile, presets, random generator   (no GPU, no codecs)
src/media/      FFmpeg decode, encode, probing, proxies                          (milestone 1)
src/analysis/   clip scoring, masks, beat tracking                               (milestone 4)
src/editor/     auto-editor, pacing profiles, locks                              (milestone 5)
src/audio/      mixer, sound placement, ducking, limiter, loudness               (milestone 6)
src/render/     GPU device, compositor, text, effects
src/ui/         ImGui renderer, timeline, panels
src/app/        entry point, command line, system check
shaders/        bgfx shader sources, compiled per graphics API at build time
assets/         fonts, LUTs, default sound bank, brand logos
config/         brand profile, safe zones
tests/          unit tests; later, golden-frame and golden-audio tests
```

## 6. Functional requirements

Status: **Done** in the current milestone, or the milestone number where it is planned.

### FR-1 Output formats and framing

| Id | Requirement | Status |
| --- | --- | --- |
| FR-1.1 | Built-in formats: 16:9 (3840x2160, 1920x1080), 9:16 (2160x3840, 1080x1920), 1:1 (2160x2160, 1080x1080), 4:5 (2160x2700, 1080x1350). All dimensions even. | Done |
| FR-1.2 | Custom formats can be added in a data file (for example a Steam capsule animation or a 21:9 banner). | Done: `config/formats.json` |
| FR-1.3 | Reframing per clip and per format, one of: **Fill** (crop to fill, position adjustable), **Fit with blurred background** (whole frame centered over a blurred, darkened, enlarged copy of itself), **Tracked** (crop follows the action). | Done: Fill, Fit (blurred or black) and Tracked (the automatic edit follows the hero in every non-landscape shape) |
| FR-1.4 | Tracked framing follows the center of on-screen activity, smoothed by a critically damped spring with a speed limit, so the crop never jitters and never whips. The path is stored in the project and can be overridden with keyframes. | Done: the path is found by dynamic programming, then steadied by a critically damped spring run forward and back with a speed limit (0.6 widths per second); places set by hand (`keys`, Inspector "Across here") correct it or, without a path, pan the crop |
| FR-1.5 | Scaling filter per source: **Smooth** (Lanczos-quality) or **Pixel-sharp** (nearest-neighbor to the nearest whole multiple, then a small smooth step to the final size, which avoids uneven pixel widths). | Done (Catmull-Rom; anti-aliased nearest neighbor) |
| FR-1.6 | Safe-zone guides in the preview for each platform, loaded from `config/safe_zones.json`. Text layouts keep inside them automatically. | Done: text keeps inside the combined margins for the output shape; the preview shows that one guide (per-platform outlines: M7) |
| FR-1.7 | Text and logo layouts are defined once with anchors and may be overridden per format, because a 16:9 layout does not survive a 9:16 crop. | Done: anchors and per-shape safe areas; a text or picture can have its own position and size in any output shape (Inspector: "Place it differently in 9:16"; `per_shape`) |

### FR-2 Brand profile, type and cards

| Id | Requirement | Status |
| --- | --- | --- |
| FR-2.1 | A global brand profile, `brand_config.json` in the user's preferences folder (copied from the program's `config/brand_config.json` on first run, so updates and read-only installs keep it): studio and game names and logos, calls to action, feature callouts, platform badges, colors, fonts, default LUT, end-card settings. Paths are relative to the file; files that come with the program are written as `{app}/...`. | Done |
| FR-2.2 | The profile is validated on load. Errors name the offending key. Missing logos are warnings, not failures. | Done |
| FR-2.3 | The profile is editable in the interface and saved atomically. | Done: the Brand tab edits everything in the profile, imports its files and saves as you go |
| FR-2.4 | A project may override any brand value without changing the global profile. The Brand tab edits either "All projects" (the profile) or "This project only" (only what differs is kept in the project, with undo); exports, thumbnails and the command line use the project's values. | Done |
| FR-2.5 | Bundled fonts, all SIL Open Font License: Anton, Bebas Neue, Cinzel, Oswald (display); fourteen brutal display faces (Metal Mania, New Rocker, Pirata One, Nosifer, Rubik Wet Paint, Butcherman, Eater, Creepster, Protest Revolution, Road Rage, Rubik Distressed, Rubik Dirt, Rubik Glitch, Black Ops One); Montserrat (callouts); Inter (interface). Bundled fonts are offered in a list in the Brand tab; any other TTF or OTF can be chosen. | Done |
| FR-2.6 | Logos: PNG with alpha. Animated logos: video with alpha (WebM VP9, ProRes 4444). | Done: any logo, card picture or placed picture can be a moving one (WebM VP8/VP9 alpha, decoded by a second built-in decoder; ProRes 4444; QuickTime Animation; GIF; APNG). Cards play it once and hold the last frame; small logos and pictures loop; stills (box art) use the last frame |
| FR-2.7 | Text rendering: FreeType at exact output size, HarfBuzz shaping and kerning, tracking, fill, outline, soft shadow, sub-pixel positioning. | Done |
| FR-2.8 | Text animations: slam with shake, glitch reveal, wipe, fade, per-letter stagger; each with an eased curve and a duration in beats or frames. | Done: slam, rise, fade, glitch reveal, wipe and letter by letter (each letter rises into place after the one before; a long line starts its letters closer together so the arrival stays about a second) |
| FR-2.9 | Cards: optional intro sting (studio logo, optional rating or content notice), feature callouts mid-roll, end card (game logo, call to action, badges, legal line) held over the music's tail. | Done: an optional content notice (your text and rating picture, set in the Brand tab) opens a trailer before the studio card, each ending on a beat; end card (on a blurred frame of the footage, animated), callouts and a music credit |

### FR-3 Footage analysis

| Id | Requirement | Status |
| --- | --- | --- |
| FR-3.1 | Each source is analyzed once at low resolution. For every quarter second: motion amount, flash intensity (sudden brightness change), audio transient strength, and where in the frame the activity is. | Done. Also measured: steady camera travel (running, walking on), which is taken out of the motion amount and marks a moment down unless a hit is heard or seen in it, so that shots are chosen for blows rather than for scrolling. For vertical, square and portrait crops: the place on screen where the game keeps the hero is found per capture, and the hero is followed through the capture, so that each shot's crop moves with them (motion tracking). Vertical crops are pushed in by a quarter at the height of the action |
| FR-3.2 | Ignore masks: rectangles excluded from analysis so that health bars, timers and counters do not register as action. Presets (none, top and bottom bars, corners) and a mask editor. Masks are stored per source and can be saved as a named preset for the game. | Done: presets (bars, corners) in Auto Edit; areas drawn over the footage in Mark footage (click to remove), listed in the Inspector, copied to all footage, saved by name in the preferences and used in any project; `--ignore` on `new` and `make` |
| FR-3.3 | Optional HUD crop: enlarge 100 % to 115 % on export to push edge-of-screen interface or debug text out of frame. | Done |
| FR-3.3a | A HUD the game cannot hide: per-capture edge trims (the rest is enlarged to fill the frame) and up to 8 blur patches for elements too far in from the edge to trim. Both apply in every format, the preview and the export. | Done |
| FR-3.3b | Automatic HUD detection: interface that stays put while the game moves is found by sampling every capture, then trimmed (strips across the top or bottom) or blurred (isolated read-outs, and panels that come and go beside the fixed HUD). On by default in `make`; a button in the editor; `--detect-hud` on `new`. | Done |
| FR-3.4 | Rejection of unusable footage: static screens, near-black frames, fades, very low activity. Rejected ranges are shown on the source and can be re-enabled. | Done: rejection with a quarter-second margin around each rejected stretch; the stretches are shown striped in Mark footage, and an "allow" mark (or "Allow all skipped parts") re-enables them |
| FR-3.5 | Manual marks: you can mark any range of a source as "must use", "never use", or tag it (for example "gore", "boss", "finisher"). Marks outrank scores. | Done for "must use" and "never use" (Mark footage..., `sources[].marks`); tags not yet |
| FR-3.6 | Results are cached beside the project. Changing a mask re-scores without decoding again where possible. | Done: the analysis is cached per file and masks; each capture's small grey pictures are kept beside it (deflated, within a 4 GB budget, oldest let go first), so a mask change re-scores them without decoding, with results identical to a fresh analysis |

### FR-4 Music analysis and automatic editing

| Id | Requirement | Status |
| --- | --- | --- |
| FR-4.1 | From the music: tempo, beat times, bar lines, and an energy curve with section boundaries. | Done: tempo, beats, bar lines, per-beat energy, and the parts of the music (quiet, build, drop, steady), which change on bar lines and are shown as a strip under the music on the timeline. A trailer or teaser starts its fast montage on a drop |
| FR-4.2 | Every detected value can be corrected by hand: tempo (typed or tapped), first-downbeat position, half or double time, section boundaries. Heavy music defeats automatic tempo detection often enough that this is required, not optional. | Done: tempo typed or tapped, half and double, the bar start moved by one to three beats (`--bpm`, `--bar-shift`), and the music's big moment placed by hand (**Set at the playhead**, `--drop`). Other part boundaries are not editable; only the drop changes the edit |
| FR-4.3 | Pacing profiles, stored as data: **Teaser** (15 to 30 s), **Gameplay trailer** (60 to 90 s, three acts), **Social loop** (10 to 15 s, last frame cuts cleanly to the first). | Done as built-in profiles |
| FR-4.4 | Generation is controlled by a 64-bit seed. Same inputs and seed give the same edit on every system. | Done |
| FR-4.5 | The music is edited to length when the video is shorter than the track: the editor chooses a start bar and an ending (natural end, or a cut on a bar line with a tail). | Done: of the bar lines loud enough to open on, the passage that is loud throughout and strongest at the end wins, best of all one that ends just before the music drops (the end of a section); music is left over for the end card. Slow music, cut on half-beats, still starts and ends on its own bar lines |
| FR-4.6 | A project can hold several cuts (for example a 60 s trailer and a 15 s loop) that share sources and analysis. | Done: each cut keeps its own music start, music plan, version, kind and length; the timeline's cut list adds a trailer, teaser or loop (edited at once), copies, renames and removes cuts; Export can make every cut; `autoedit --cut` |

### FR-5 Timeline and manual control

| Id | Requirement | Status |
| --- | --- | --- |
| FR-5.1 | Tracks: video, overlays (text, logos), music with waveform and beat grid, game audio, trailer sound effects, voice-over. | Done except a separate game-audio row: video and overlay rows; a music row with the waveform as the cut plays it (joined songs in turn) and the beat grid, bar lines taller; sound effects as colored ticks; voice-over and other sounds as rows with their waveforms. The captures' own sound is set per shot in the inspector |
| FR-5.2 | Lock any clip, transition, overlay or sound event. "Re-roll unlocked" regenerates everything else around the locked items, keeping cuts on beats. | Done for clips and text overlays |
| FR-5.3 | Direct editing: trim, slip, move and replace clips; snap to beats or frames; change a transition; edit text in place. | Done through the inspector on a magnetic timeline (clips always end to end); beat snapping M4, transitions M5 |
| FR-5.4 | Transitions: hard cut, whip pan (four directions), zoom punch, RGB glitch, flash, luma wipe, dip to black. Each has a length in frames and a matching sound. | Done, except the luma wipe, plus zoom-through, color flash, dip to white, strobe, shutter, blinds, drop-in and impact. The amount, style (or a hand-picked set), speed and sounds of automatic transitions are settings. Each effect uses only the shot on screen, so it needs no spare footage |
| FR-5.5 | Speed ramps per clip with a curve. Slow motion repeats frames rather than blending them. | Done: fast lead-in, slow section, return to normal, blended over six frames; placed automatically on a few long, intense shots |
| FR-5.6 | Preview playback with sound, using proxies, at interactive speed. Side-by-side preview of two formats. | Done: playback with sound, clocked by the sound card; **Compare** shows a second shape beside the preview, in step while playing. Proxy files are not made: playback keeps up at full speed in testing; they can come later if large footage needs them |
| FR-5.7 | Undo and redo for every change, including re-rolls (the last 200 steps; a dragged control counts as one). | Done |
| FR-5.8 | Autosave and crash recovery. Project files are written atomically and carry a version number; older projects open in newer builds. | Done |
| FR-5.9 | Media that has moved is reported and can be relinked, one file or a whole folder. | Done: missing files are looked for beside the project when it opens, and **Footage > Find missing files...** searches a folder you choose |

### FR-6 Sound

| Id | Requirement | Status |
| --- | --- | --- |
| FR-6.1 | A sound bank in folders by kind: risers, whooshes, impacts, stingers. Your own sounds can be added by dropping files into the folders. | Whooshes, impacts and risers are synthesized by the program, so nothing has to be licensed or supplied. Done: sounds are imported per project in the editor (or `--sound`), and files in `assets/sfx/` named `whoosh*`, `impact*` or `riser*` replace them, trimmed, leveled and aligned automatically |
| FR-6.2 | Automatic placement: risers ending on section changes, whooshes centered on whip pans and zoom punches, impacts on title slams and the strongest cuts. Placement is seeded, lockable and editable like everything else. | Done: automatic placement and locking, and effects are added, moved, changed and removed by hand on the timeline |
| FR-6.3 | Four buses: music, game audio, trailer effects, voice-over; each with level, mute and solo. | Levels for music, game sound (overall and per clip) and effects done. Done: a voice-over or any other sound file is placed on the timeline with its own level (**Add sound...**). Done: each part can be muted or heard alone |
| FR-6.4 | Automatic ducking of music under impacts and voice-over, with adjustable depth, attack and release. | Done: 3 dB for the first moment of an impact, back within a fifth of a second (whooshes and risers do not duck); under a voice or other sound by that sound's own depth, set in the Inspector (**How far**, 0 to 24 dB), 5 ms down and 300 ms back. Attack and release are fixed |
| FR-6.5 | Mastering: integrated loudness normalized to a target (default -14 LUFS), then a look-ahead limiter holding true peak under -1 dBTP. The written file is measured again and the result recorded in the export report. | Done; the result is printed by `render`. The preview is not mastered, so it is quieter or louder than the export |
| FR-6.6 | Internal audio format: 48 kHz, 32-bit float, stereo. All inputs are resampled to it. | Done |

### FR-7 Rendering and export

| Id | Requirement | Status |
| --- | --- | --- |
| FR-7.1 | Rendering is offscreen at the exact output size, in 16-bit float, whatever the monitor. | Done |
| FR-7.2 | Color: sources are converted from their tagged matrix and range (BT.709 or BT.601, limited or full) with untagged files guessed by a stated rule and overridable per source. Output is BT.709, limited range, correctly tagged. | Done (per-source override: M3) |
| FR-7.3 | Master format: MP4, H.264 High profile, 4:2:0 8-bit, constant frame rate, AAC 48 kHz at 320 kb/s, index at the front of the file. Quality-targeted encoding with a bit-rate ceiling suited to the platform. | Done |
| FR-7.4 | Optional archive format: MOV, ProRes 422 HQ, PCM audio, for handing to an editor or re-encoding later. | Done |
| FR-7.5 | Batch export: any set of cuts and formats queued in one go, with progress, time remaining and cancel. A failed item does not stop the queue. | Done: each export is a separate background process |
| FR-7.6 | Command line: one command (`tbr_studio make <files> -o <folder>`) goes from captures and a song to every format plus the thumbnail, with `--presets`, `--4k`, `--seed`, `--profile`. Exit code is non-zero on any failure, and one failed format does not stop the others. | Done |
| FR-7.7 | Output is written to a temporary name and renamed when complete and verified, so a partial file is never mistaken for a finished one. Free disk space is checked first. | Done: an export or a proxy that the drive has no room for stops before it starts, saying how much it needs and how much is free |
| FR-7.8 | File names follow a pattern, default `TBR_<cut>_<format>_<fps>fps_v<nn>.mp4`. Existing files are never overwritten without asking. | Done: a new version number is used instead |
| FR-7.9 | An export report (JSON) beside each file: project, cut, seed, program version, format and encoder, duration, measured loudness and peak, warnings. | Done |
| FR-7.10 | Poster frame export (PNG) from any frame, at any format, for thumbnails. | Done: **Save this frame** in the Export panel, and `render --still N` |
| FR-7.11 | A box-art thumbnail (1280 x 720 by default), one of every set of thumbnails: the game as a big-box release at an angle, built from the brand profile's key art, logo, colors and fonts, with an optional headline. Also `tbr_studio thumbnail`. | Done |
| FR-7.12 | A set of thumbnails and covers from the video's best moments, written with every export and from a window of its own: seven different ideas (two of them clickbait for fun) in the sizes of YouTube, TikTok/Reels/Shorts, Instagram and square, with the user's own words, other moments, or a chosen frame. Also `tbr_studio thumbnails`. | Done |
| FR-7.13 | Any thumbnail but the box art can be changed by hand in the window: circles, arrow, words and picture dragged and resized, its own words, zoom, brightness, color and moment. Changes show at once, are saved by themselves and can be continued after a restart. | Done |

### FR-8 Diagnostics

| Id | Requirement | Status |
| --- | --- | --- |
| FR-8.1 | `tbr_studio --doctor` reports library versions, available encoders and decoders, bundled fonts and the brand profile, and exits non-zero if anything required is missing. | Done |
| FR-8.2 | `--doctor --gpu` starts the graphics backend, renders a 3840x2160 16-bit float frame offscreen, reads it back and checks the pixels. | Done |
| FR-8.3 | A log file per session with enough detail to diagnose a failed export without reproducing it. | Done: every run, editor or command line, writes its own log file (the command, the settings, each export's start and result, warnings and errors); the newest 30 are kept. **File > Show log files** opens the folder and `--doctor` prints this run's file |
| FR-8.6 | `tbr_studio new` creates a project from files and `tbr_studio autoedit` builds its edit, so a folder of captures becomes a trailer without opening the window. | Done |
| FR-8.5 | `tbr_studio render <project> <output>` renders a cut to a movie, or with `--still N` one frame to a PNG, in any output format. | Done |
| FR-8.4 | `tbr_studio probe <file>` describes a media file as the studio sees it. `tbr_studio testpattern` writes a reference movie (bars, ramp, moving marker, beep and flash) for checking color and sync through any player or upload. `tbr_studio transcode` converts one capture to one output format. | Done |

## 7. Quality requirements

| Id | Requirement |
| --- | --- |
| Q-1 | **Sync.** Audio and video in any export differ in length by less than one audio sample period times the frame count rounding, and never drift: a click placed on frame N is on frame N at the end of a ten-minute timeline. Verified by an automated test. |
| Q-2 | **Constant frame rate.** Variable-rate captures (OBS, ShadowPlay, ReLive, macOS screen recording) are conformed on decode. Output frame timestamps are exactly regular. |
| Q-3 | **Color.** A test pattern passed through import and export returns the same values within one 8-bit code value. |
| Q-4 | **Memory.** Peak memory is bounded and independent of source length. Target: under 4 GB of RAM and under 2 GB of video memory for a 4K export. |
| Q-5 | **Responsiveness.** The interface never blocks on decoding, analysis or export. Scrubbing shows a frame within 100 ms using proxies. |
| Q-6 | **Reproducibility.** Same project, seed and build give an identical edit everywhere, and identical pixels on the same graphics backend. Video encoded with x264 is byte-identical on the same machine. |
| Q-7 | **Robustness.** Corrupt or truncated media, a full disk, a missing font or a lost GPU device produce a clear message and never a crash or a damaged project. |
| Q-8 | **Portability.** Builds and passes its tests on Windows 10 and 11 (x64), macOS 13 or newer (Apple silicon), and current Ubuntu LTS and Arch Linux (x64). |
| Q-9 | **Testing.** Core logic has unit tests. The auto-editor has determinism tests. The renderer has golden-frame tests with a small tolerance per backend. The mixer has bit-exact golden tests. |
| Q-10 | **Paths and text.** File names and on-screen text are UTF-8 throughout, including on Windows. |

## 8. Out of scope for version 1

- HDR input or output. HDR captures are rejected with an explanation, not silently tone-mapped.
- A general multi-layer editor (picture-in-picture, keying, masks, arbitrary keyframing).
- Recording voice-over inside the program. Recorded files can be imported.
- Uploading to platforms, scheduling posts, or writing captions and hashtags.
- Machine-learning models (scene understanding, speech recognition, upscaling).
- Interlaced, anamorphic or rotated sources.
- Rendering on a machine with no graphics session.

## 9. Milestones

Each milestone ends with something you can run and judge.

| Milestone | Deliverable | Proof |
| --- | --- | --- |
| **M0 Foundation** (done) | Build system, pinned dependencies, system check, exact time, formats, brand profile, application shell | Builds from CLion; tests pass; `--doctor --gpu` passes |
| **M1 Media in and out** (done) | Probe, decode with frame-rate conform and color handling, audio decode and resample, H.264 and ProRes export | A capture goes in and comes out in every format with correct color and sample-exact sync |
| **M2 Compositor** (done) | Offscreen pipeline, scaling filters, reframing modes, LUT grade, text, logos, static end card | A hand-written project renders from the command line in all formats |
| **M3 Editor** (done as a review-and-adjust editor) | Timeline, proxies, playback with sound, trimming, undo, save, autosave, relink | A trailer can be cut by hand |
| **M4 Analysis** (done) | Clip scoring, masks, rejection, marks, beat and section detection with manual correction | Scores and beat grid are visible and correctable in the interface |
| **M5 Auto-editor** (done) | Pacing profiles, seeded generation, locks and re-roll, transitions, animated text, speed ramps | One click gives a watchable first cut |
| **M6 Sound** (done) | Sound bank, automatic placement, buses, ducking, limiter, loudness | Exports meet the loudness target and sound finished |
| **M7 Delivery** | Batch export, command line, safe zones, tracked reframing, reports, poster frames, packaging | One command produces every deliverable |

## 10. Open questions

None of these block milestone 1. Each has a default that will be used until you say otherwise.

**Footage and the game**

1. **What do your captures look like?** Resolution, frame rate, capture tool, codec.
   *Default assumed:* OBS or similar, 1080p or 1440p, 60 fps, H.264 or HEVC, SDR.
2. **What is the game's native render resolution, and does it scale by whole multiples?**
   This decides how "pixel-sharp" scaling should behave. *Default:* treat sources as
   pixel art only when you flag them.
3. **Can the game capture without the HUD,** or with a debug toggle that hides it?
   Clean captures make better trailers than cropped ones. Masks and HUD crop exist either way.
4. **Is the game audio in the captures usable** (no voice chat, no music baked in)? If the
   game's own music is in the capture it will clash with the trailer music.
   *Default:* game audio is included at low level and can be muted per clip.
5. **How much footage per session?** Ten clips of 30 s, or three hours of raw capture?
   This sets how aggressive automatic rejection must be and how much the cache matters.

**Deliverables**

6. **Which deliverables matter most, in order?** Steam store trailer, YouTube, TikTok,
   Reels, Shorts, paid ads. Paid ads have stricter rules than organic posts.
7. **Different lengths per platform?** For example a 60 s trailer for Steam and YouTube
   and a 15 s loop for TikTok from the same footage. *Default:* yes, several cuts per project.
8. **Is 4K vertical needed?** TikTok and Instagram serve at most 1080x1920 at the time of
   writing, so a 4K vertical master mostly benefits YouTube Shorts and archiving.
   *Default:* export both; it costs little.
9. **Gore and advertising rules.** Paid placements and some storefront slots restrict
   graphic violence. Do you want a "safe for ads" variant that excludes clips you tag
   as gore? *Default:* tagging is supported; variants are built when asked.
10. **Any required cards?** Age rating, "gameplay captured on PC", "work in progress",
    wishlist date, legal line.
11. **Localization.** Will on-screen text be translated? The bundled display fonts are
    Latin only; other scripts need extra fonts. *Default:* English only, but text is
    shaped by HarfBuzz so other languages are a font away.

**How it is used**

12. **Who runs it, and where?** Only you, built from source? Teammates who need an
    installer? A build server with no screen? This decides packaging, code signing,
    and whether display-less rendering moves into scope.
13. **What hardware?** GPU model and memory on each machine. Sets realistic export-time
    targets and decides which hardware encoders are worth supporting first.
14. **Music.** Is the soundtrack yours (the game's original music) with no Content ID
    claims? Will you supply stems or only stereo mixes? Stems would allow better ducking.
15. **Voice-over.** Planned at all? If so it becomes a first-class track earlier.
16. **Sound bank.** The repository ships no sound effects yet. Do you have a licensed
    library, or should a set of CC0 sounds be assembled and bundled?
17. **Logos.** Please add `studio_logo.png` and `game_logo.png` (see
    `assets/brand/README.md`). Is there an animated logo sting?
18. **Brand colors.** The profile ships with placeholder red and amber. What are the real ones?
