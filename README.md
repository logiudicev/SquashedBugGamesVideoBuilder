# TBR Trailer Studio

Automated promo and trailer builder for **Titans: Blood Rage** by Squashed Bug Games.
Feed it gameplay captures and a music track; it cuts a beat-synced edit, lets you
adjust it, and exports mastered videos for every common aspect ratio at up to 4K.

Standalone C++20 program for Windows, macOS and Linux, built with CMake and vcpkg.

**Status: milestones 0 to 6 of 7.** In place and tested: the build system and every
third-party library, the exact timebase, output formats, the brand profile, the
application shell, and the media layer (reading any capture with frame-rate conform
and correct color, sample-exact sound, writing H.264/AAC MP4 and ProRes/PCM MOV), and
the GPU compositor (a project file rendered offscreen at any size up to 4K, with
pixel-sharp or smooth scaling, fill or blurred-fit framing per output shape, kerned
text with outline and shadow, logos, a color grade from a `.cube` table, and the
end card), the editor (preview with sound in any format, adjust anything with undo,
export every format in the background), music and footage analysis, and the automatic
editor: **drop in captures and a music track and get a beat-synced
cut**, built and played without pressing anything, whose shots shorten as the music builds, with the most intense moments at the
peak, menus and black frames left out, and vertical crops aimed at the action.

It also places transitions (31 kinds: whip pans, zoom punches and zoom-throughs,
flashes in white or your accent color, glitches, strobes, shutters, blinds, drop-ins,
impacts and more). How many (none, a few, some or lots), which style (mixed, punchy,
smooth, glitchy, or ones you tick), how fast, and whether each gets a sound are
settings; the montage gets a big one of its own. It adds sound effects it synthesizes itself
(a whoosh on each moving transition, an impact where the title lands, a riser into
the montage), dips the music under them, and masters the finished sound to
streaming loudness with a true-peak ceiling.

Text is animated (titles slam in, callouts rise over an accent bar), the end card
is built on a blurred frame of the footage, and a music credit (song, artist, album)
slides into the corner at the start, music-video style.

A few of the longer, more intense shots get a speed ramp: fast into the moment,
slow motion through it, back to normal.

Still to come: installers (today the downloads are archives to unpack). The plan, the technology choices and the open
questions are in [docs/REQUIREMENTS.md](docs/REQUIREMENTS.md).

Reports: status write-ups, newest first, are in [docs/reports/](docs/reports/). Latest:
[wrap-up, 2026-12-18](docs/reports/wrapup-2026-12-18.md) (what shipped, branches, and every requirement still open).

**Tried on real material once:** four captures of the game and one track from its
soundtrack. That run changed the pacing rules (slow tempos are cut in half-beats,
quiet intros are skipped, dull footage is never chosen). Of a long song, the edit
uses the passage that ends where a section ends, so it stops as the music drops. Expect more tuning as more
footage goes through it.

![The editor: preview, timeline, inspector and export](docs/images/editor.png)

What you can run today:

| Command | What it does |
| --- | --- |
| `tbr_studio [project.tbrproj]` | Opens the editor |
| `tbr_studio new <project.tbrproj> <captures...> <music>` | Creates a project from files |
| `tbr_studio moments <capture.mp4>` | Shows what the automatic editor sees in a capture: its best moments, and for every quarter second the score, movement, camera travel, flashes and sound hits. Fights score high; running across the level (steady camera travel) is marked down. It also says where on screen the hero usually is, which is where vertical crops are kept |
| `tbr_studio autoedit <project.tbrproj> --profile trailer` | Builds the edit automatically (`teaser`, `trailer` or `loop`; `--seed` for another version; `--hud bars` to ignore HUD areas; `--cut Loop` to make another cut beside the first) |
| `tbr_studio spotlight <project.tbrproj> --character "Kara" --move "Rising Slash=gameplay01:2-6.5, gameplay02:10-13"` | Makes the project a character spotlight: the character, a portrait (`--portrait`), and each move with the clips that show it (`--cut-speed 0.5/1/2/4`, `@2` after a move's name for its own, `--link "Wishlist=https://..."` for a QR code on the end card, `--end-card 8` for how long it holds, `--then-music song2.mp3` for songs that follow the first, joined on bar lines, the last looping). Then `autoedit` builds it to the music and prints YouTube chapter times |
| `tbr_studio devlog <project.tbrproj> --recording talk.mp4 --episode "Devlog #12" --chapter "Combat@1:05" --chapter "Bosses@4:30"` | Makes the project a dev log: your narrated recording stays the main sound, with a hook up front, the title card, pauses cut (`--silence 0.8`), zoom punches, gameplay cut-aways (`--cutaway gameplay01.mp4`, default every other video), chapter cards, a progress bar, the episode as a lower third, and a music bed (`--duck 18` dB under the voice). `--hook 2:10-2:14` picks the opening; `--off zoom,music` turns polish off (`hook`, `title`, `trim`, `zoom`, `cutaways`, `music`, `chapters`, `bar`, `lowerthird`, `captions`), `--on` back on. `--hear-words` hears the recording's words on this computer for word-by-word captions (`--model ggml-base.en.bin`, or the model the app downloaded); `--words talk.srt` takes them from subtitles instead. `--link` and `--end-card` as for spotlights. Then `autoedit` builds it; the export report lists the chapter times |
| `tbr_studio --doctor` | Checks every library, encoder, decoder, bundled font and the brand profile |
| `tbr_studio --doctor --gpu` | Also starts the GPU backend and renders a 3840x2160 16-bit frame offscreen, the path 4K export will use |
| `tbr_studio --list-presets` | Prints the output formats |
| `tbr_studio probe <file>` | Describes a capture: codec, size, frame rate (and whether it is variable), color, sound |
| `tbr_studio transcode <in> <out.mp4> --preset 9x16-1080p` | Converts one capture to one output format: constant 60 fps, picture fitted, sound in sync. Add `--prores` (with a `.mov` name), `--draft`, `--pixel-sharp`, `--fps` |
| `tbr_studio render <project.tbrproj> <out.mp4> --preset 9x16-2160p` | Renders a cut of a project. `--still 120` with a `.png` name renders one frame instead. See [docs/PROJECT_FORMAT.md](docs/PROJECT_FORMAT.md) |
| `tbr_studio make captures/*.mp4 song.mp3 -o out/` | Does everything in one go: creates the project, edits it to the music, renders every shape (1080p, or 4K with `--4k`) and writes the thumbnails into `out/` |
| `tbr_studio thumbnails <project> <folder>` | Makes a set of thumbnails and covers from the video's best moments, for YouTube, TikTok, Reels, Shorts, Instagram and square. `--words "ONE\|PUNCH"`, `--set 2` for the next best moments, `--frame 1000` for a moment of your own, `--place youtube` for one place only |
| `tbr_studio thumbnail <out.png>` | Writes a 1280 x 720 box-art thumbnail (the game as a big-box release) from the brand profile. `--headline "OUT\|NOW"` adds words beside the box, `--size 1920x1080` changes the size, `--turn -32` shows the other side |
| `tbr_studio testpattern <out.mp4> --preset 16x9-2160p` | Writes a reference movie (bars, ramp, moving marker, beep and flash each second) for checking color and sync through a player or an upload |
| `tbr_tests` | Unit tests |
| `tbr_gpu_tests` | Compositor and renderer tests (need a display; set `TBR_TEST_BACKEND` to choose the backend) |

**Tested so far:** Ubuntu 24.04, GCC 13, x64, by hand. Every push is also built and
tested on Linux, Windows and macOS by GitHub Actions (`.github/workflows/ci.yml`);
the badge of truth for the other two systems is the latest run there.

---

## Contents

0. [Or skip building: download a ready-made copy](#0-or-skip-building-download-a-ready-made-copy)
1. [Install the build tools](#1-install-the-build-tools)
2. [Install vcpkg](#2-install-vcpkg)
3. [Get the source](#3-get-the-source)
4. [Open and build in CLion](#4-open-and-build-in-clion)
5. [Run it](#5-run-it)
6. [Build from a terminal](#6-build-from-a-terminal)
7. [Add your logos and brand settings](#7-add-your-logos-and-brand-settings)
8. [Troubleshooting](#8-troubleshooting)
9. [Third-party libraries](#9-third-party-libraries)
10. [Repository layout](#10-repository-layout)

---

## 0. Or skip building: download a ready-made copy

On the repository page open **Releases** and download the file for your computer from the
latest release: `TBR-Trailer-Studio-linux.tar.gz`, `TBR-Trailer-Studio-windows.zip` or
`TBR-Trailer-Studio-macos.tar.gz`. Unpack it and run `tbr_studio` from the
`TBR-Trailer-Studio` folder; the fonts, brand profile and settings sit next to it.

- **Linux:** it is built on Ubuntu 24.04 and needs that or something newer (Fedora 40,
  Debian 13 and the like). Nothing has to be installed:

  ```bash
  tar xzf TBR-Trailer-Studio-linux.tar.gz
  ```

  ```bash
  ./TBR-Trailer-Studio/tbr_studio
  ```

  The window opens through X11 where the desktop offers it (GNOME, KDE and the rest all
  do, also under Wayland) and through Wayland otherwise; set `SDL_VIDEODRIVER=wayland`
  or `x11` to choose yourself. Open, Save and the other file windows are the desktop's
  own. On a desktop that has none to offer, the studio shows its built-in file window
  instead; **File > Use the built-in file window** makes that the rule.

  If something looks wrong, `./TBR-Trailer-Studio/tbr_studio --doctor --gpu` prints what
  the program found on the machine.
- **macOS:** the copy is not signed, so the first time run `xattr -dr com.apple.quarantine TBR-Trailer-Studio`
  in Terminal, or right-click the program and choose Open.

For the very latest state between releases: every successful run of the checks also packages
the program. Open **Actions**, pick the latest green run, and under **Artifacts** download
`tbr-studio-Linux`, `tbr-studio-Windows` or `tbr-studio-macOS`.

Artifacts are kept for 30 days. To change the program, build it yourself as described below.

## 1. Install the build tools

You need a C++20 compiler, CMake 3.25 or newer, Ninja, and Git. CLion bundles CMake
and Ninja, so only the compiler and a few helper tools must be installed by hand.

### Windows 10 / 11

1. Install **Visual Studio 2022** (the free Community edition or the Build Tools) with
   the **Desktop development with C++** workload. CLion uses its compiler; you do not
   need to open Visual Studio itself.
2. Install **Git for Windows**.

MinGW is not supported: vcpkg's Windows packages are built for the Microsoft compiler.

### macOS 13 or newer (Apple silicon)

```bash
xcode-select --install
```

```bash
brew install cmake ninja pkg-config nasm autoconf automake libtool
```

### Ubuntu 24.04 or newer

```bash
sudo apt install build-essential git cmake ninja-build pkg-config curl zip unzip tar nasm autoconf automake autoconf-archive libtool libltdl-dev bison gperf python3 python3-jinja2
```

vcpkg does not build the windowing system libraries on Linux; it uses the system's.
Install their development packages:

```bash
sudo apt install libx11-dev libxext-dev libxrandr-dev libxi-dev libxfixes-dev libxcursor-dev libxss-dev libxtst-dev libxrender-dev libxinerama-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libgl1-mesa-dev libegl1-mesa-dev libvulkan-dev
```

### Arch Linux

```bash
sudo pacman -S --needed base-devel git cmake ninja pkgconf curl zip unzip tar nasm autoconf automake autoconf-archive libtool bison gperf python python-jinja libx11 libxext libxrandr libxi libxfixes libxcursor libxss libxtst libxrender libxinerama libxkbcommon wayland wayland-protocols libdecor mesa vulkan-headers vulkan-icd-loader
```

## 2. Install vcpkg

vcpkg downloads and builds the third-party libraries listed in `vcpkg.json`. If you
already have a vcpkg checkout from another project, reuse it and skip to step 2.2:
this project pins its own library versions, so sharing one vcpkg is safe.

### 2.1 Clone and bootstrap

Windows (PowerShell):

```bash
git clone https://github.com/microsoft/vcpkg.git C:\dev\vcpkg
```

```bash
C:\dev\vcpkg\bootstrap-vcpkg.bat -disableMetrics
```

macOS and Linux:

```bash
git clone https://github.com/microsoft/vcpkg.git ~/vcpkg
```

```bash
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
```

An existing checkout must be recent enough to know the pinned versions. If the first
configure reports an unknown baseline, update it:

```bash
git -C ~/vcpkg pull
```

### 2.2 Tell the project where vcpkg is

The build looks for vcpkg in the environment variable `TBR_VCPKG_ROOT`, and if that
is not set, in `VCPKG_ROOT`.

**Windows: use `TBR_VCPKG_ROOT`.** Visual Studio's developer environment, which CLion
loads for the Visual Studio toolchain, overwrites `VCPKG_ROOT` with a copy of vcpkg
bundled inside Visual Studio. That copy cannot build this project. In PowerShell:

```bash
setx TBR_VCPKG_ROOT C:\dev\vcpkg
```

Then restart CLion (an application that is already open keeps its old environment).

**macOS** (zsh):

```bash
echo 'export VCPKG_ROOT="$HOME/vcpkg"' >> ~/.zprofile
```

**Linux** (bash; use your shell's profile file if different):

```bash
echo 'export VCPKG_ROOT="$HOME/vcpkg"' >> ~/.profile
```

On macOS and Linux, log out and in again (or start CLion from a new terminal with
`clion .`) so that CLion sees the variable. If `VCPKG_ROOT` is already set for your
other projects, there is nothing to do.

If you would rather not set a global variable, see
[Using CLion's vcpkg panel instead](#using-clions-vcpkg-panel-instead).

## 3. Get the source

```bash
git clone https://github.com/logiudicev/SquashedBugGamesVideoBuilder.git
```

Or in CLion: **File > New > Project from Version Control**, paste the URL.

Fonts are stored in the repository as ordinary files; there are no submodules and
Git LFS is not used.

## 4. Open and build in CLion

1. **File > Open**, choose the cloned folder.
2. CLion finds `CMakePresets.json` and shows the **Open Project Wizard** (later:
   **Settings > Build, Execution, Deployment > CMake**). You will see two profiles
   created from the presets, **debug** and **release**.
   - Tick **Enable profile** for `debug` (and `release` if you want it).
   - Delete or leave disabled the plain `Debug` profile CLion may add by itself; it
     does not know about vcpkg.
3. **Windows only:** in **Settings > Build, Execution, Deployment > Toolchains**, make
   sure **Visual Studio** is the first (default) toolchain and its architecture is
   **amd64**. Presets use the default toolchain.
4. Press **OK**. CLion runs CMake.

**The first configure takes a long time: roughly 20 to 60 minutes**, because vcpkg
compiles FFmpeg, x264, bgfx and its shader compiler, SDL3 and the rest from source.
The CMake tool window shows each package as it builds. This happens once: results
are cached per machine (see [Troubleshooting](#8-troubleshooting)), so later
configures, other build folders and even fresh clones take seconds.

5. When CMake finishes, choose the **tbr_studio** target in the toolbar and press
   **Build** (hammer) or **Run**.

### Useful run configurations

CLion creates a run configuration per target. Duplicate `tbr_studio` and set
**Program arguments** to make these:

| Name | Program arguments |
| --- | --- |
| Studio | (none) |
| Doctor | `--doctor --gpu` |
| Tests | use the `tbr_tests` target, or **Run > All CTest** |

The program finds `assets/` and `config/` by walking up from its own location, so the
working directory does not matter.

### Using CLion's vcpkg panel instead

CLion has its own vcpkg integration: **View > Tool Windows > Vcpkg**, press **+**, point
it at your vcpkg folder (or let it clone one), and tick **Add vcpkg integration to
existing CMake profiles**. Then use an ordinary CLion profile instead of the presets.
The result is the same: CLion passes `-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`.
If neither that option nor one of the environment variables is present, CMake stops
with a message that says so.

## 5. Run it

First, the system check. It should end with `0 failed`:

```bash
./build/debug/bin/tbr_studio --doctor --gpu
```

On Windows the program is `build\debug\bin\tbr_studio.exe`.

You will see warnings for the two logo files until you add them
([section 7](#7-add-your-logos-and-brand-settings)); those are expected.

Then the application itself:

```bash
./build/debug/bin/tbr_studio
```

### Using the editor

The short way:

1. **Drop your gameplay captures and one music file onto the window.**
2. The edit builds itself from the most action-packed moments and starts playing.
   For a Teaser or Loop instead of a Trailer, or another version of the same edit,
   open the **Auto Edit** tab. The first time, each capture is watched once (roughly a tenth of its playing
   time); after that it is instant.
3. Press **Space** to watch it. Not quite right? **Another version** keeps the rhythm
   and changes the shots; **Ctrl+Z** brings the previous one back. Select a shot you
   like and tick **Keep this shot** (top of the Inspector): it stays through every
   further version. A shot you change by hand is kept by itself, and shows an amber
   top edge on the timeline.
   A moment that has to be in it, or a stretch that must never be (a bug, a spoiler)?
   Press **Mark footage...**, play the capture, mark the part with **I** and **O**, then
   press **M** (must use) or **N** (never use) and **Generate again**. Striped parts are
   what the program skips as still or dark; **A** (allow) lets the edit use them.
4. In **Export**, tick the formats and press **Export**. Files are written in the
   background as `<prefix>_<project>_<cut>_<format>_<fps>fps_v01.mp4` and never overwrite
   each other, also when a second export is started before the first is written.
   An export is refused, with the file's name, if footage, music, a voice-over, a
   sound or a picture it needs has been moved; anything else it had to leave out is
   shown with the finished export.

**Several cuts of one project** (a 60 s trailer, a 20 s teaser and a 15 s loop for
social posts): open the cut list at the right of the timeline buttons and choose
**New teaser**, **New loop** or **New trailer**. The new cut is edited from the
same footage at once, with its own music start, length and version; the cut you had
stays as it was. **Copy this cut** starts from the one shown, to try changes on the
side. Choosing a cut in the list shows it; **Rename this cut...** and **Remove this
cut** (Ctrl+Z brings it back) are there too. In **Export**, tick **Every cut** to
make all of them in one go.

**A dev log** instead: choose *Dev log* at the top of the panel. Drop your narrated
recording (a talking head or a narrated screen recording), any gameplay to cut away
to, and a song for the bed. Pick which video is the recording, type the episode
("Devlog #12"), and press **Mark chapters...**: play the recording (with its sound),
press **C** where each chapter starts and type its title; **I** and **O** mark the
opening hook if you want your own. **Suggest chapters** adds them at your long
pauses. Every piece of polish has its own switch, and the dev log is made again
whenever one changes.

**Captions**: tick *Word-by-word captions*. The first time, press **Download the
speech model** (148 MB, once); your words are then heard on this computer, and
nothing is uploaded. The captions show a few words at a time with the word being
said in your brand color, larger on phone formats. **Fix words** lists every phrase:
correct a name or a misheard word, or click a time to see it in the video. Already
have subtitles? **Import subtitles...** takes an `.srt` or `.vtt` file instead.

Seeing better:

| To | Do this |
|---|---|
| Zoom the timeline in or out | Hold **Alt** (or **Ctrl**) and turn the mouse wheel over it; or press **+** / **-**; or use the **-** / **+** buttons at its right end |
| See the whole timeline again | Press **\\** or **Show all** |
| Move along a zoomed-in timeline | Turn the wheel, drag with the middle or right mouse button, or drag the bar under the timeline |
| Zoom in on the picture | Turn the wheel over the preview; drag to move around; double-click to see it all |
| Make all text and buttons larger or smaller | **Ctrl +** / **Ctrl -** (**Ctrl 0** for normal), or the **View** menu |
| Step one frame / ten frames | **Left** / **Right**, with **Shift** for ten |
| Move a text, or change when it starts and ends | Drag it along the timeline, or drag either end. It sticks to nearby cuts and the playhead; hold **Shift** to place it freely |
| Make a shot longer or shorter | Drag its right-hand end on the timeline |
| Jump to the previous / next cut | **Up** / **Down** |
| Play or pause | **Space** |
| See every shortcut | **F1** |

The text size and the formats ticked in Export are remembered the next time you start.
Point at a shot that is too narrow to read and a note says what it is.
Under the shots, the **music row** shows the song as this cut plays it: its waveform
from where the cut starts the music (joined songs follow one another), and its beats,
with taller lines on the bar lines the shots cut on. Point at it for the song, the
moment in it and the tempo. Your own sounds show their waveforms too. A short
timeline panel squeezes the rows to keep them all in view.
The timeline follows the playhead while it plays, and a title can arrive with a
**Glitch** or **Wipe** as well as a slam, rise or fade (**Arrives** in the Inspector).

Adjusting by hand:

- **Choose a format** above the preview: every output shape keeps its own framing.
- **Compare** beside it shows the same moment in a second shape (for example 9:16
  next to 16:9), so you can check the framing and text of both while you edit or play.
- **Click a shot** to change it in the Inspector: where it starts in the footage, its
  length, speed, slow motion on its key moment, the transition it arrives with,
  framing, sound, and whether the footage is pixel art. On the timeline a diamond marks a transition and a colored
  tick marks a sound effect (blue whoosh, red impact, green riser).
- **Add picture...** puts any picture file on screen at the playhead (an award, a
  rating badge, a second logo, or a moving sticker: a WebM or MOV with transparency,
  or a GIF, which plays round and round); position, size and timing work as for text.
- **Add sound...** puts any sound file on the timeline at the playhead: a voice-over,
  a stinger, a one-off effect. It appears as a green bar, with its waveform, under the music. Drag it to
  move it (it sticks to cuts and the playhead; hold Shift to place it freely), drag its
  end to shorten it, press Delete to remove it. Click it for its level and for **Lower
  the music while it plays**, which is on by default so a voice is heard over the
  track. Re-rolling the automatic edit leaves your sounds where they are.
- **Sound effects by hand:** the colored ticks under the ruler are the whooshes, impacts
  and risers. Drag a tick to move it, click it for its kind and level, press Delete to
  remove it, and use **Add effect** to put a new one at the playhead. An effect you
  place or change is kept when the automatic edit is re-rolled.
- **Judging the mix:** with nothing selected, the Inspector has a level for the music,
  the game sound, the effects and your own sounds, and under them **Mute** and
  **Only this** for each. Muted parts are left out of exports too, and the Export panel
  says so in red.
- **Vertical, square and portrait videos follow the hero.** The automatic edit finds the
  player's character in each capture and moves the crop with them through every shot;
  phone-shaped (9:16) video shows a wide, sharp piece of the picture across the
  full width over a blurred copy that fills the rest, because filling the whole
  tall frame would enlarge the footage more than two times and look soft. To fill
  the frame anyway, click a shot and set **Mode** to **Fill the frame**. Click a shot to see **Following the hero** under Framing.
  The path is steadied like a camera operator's: it never jitters and never whips across the picture.
  To correct it, put the playhead where it goes wrong and drag **Across here**: the path passes
  through that place, gliding between the places you set (each listed with **Go** and **Remove**).
  **Stop following** holds the crop still so you can place it by hand; **Pan during the shot**
  then keeps the crop where it is at the playhead, and **Across here** at another moment makes it
  pan from one place to the next.
- **Add text** puts a callout at the playhead; click it to edit the words, style,
  position and timing. A text that sits well in 16:9 but not in a tall frame: choose
  9:16 above the preview, tick **Place it differently in 9:16** and give it its own
  position and size there. With nothing selected the Inspector shows the project: name,
  music, end card.
- **A HUD the game cannot hide** is found and hidden by itself when the edit is made:
  interface that stays put while the game moves is trimmed off or blurred, and the
  screen says what was done ("HUD hidden: trim the top 16 %, blur 2 areas").
  Uncheck **Hide the game's HUD** to show it again. To adjust by hand, click a shot and use **Trim top / bottom / left /
  right** to cut the strip it sits on; the picture is enlarged just enough to fill
  the frame, in every format. **Use this trim for all footage** applies it to every
  capture. Trimmed strips are also ignored when the editor looks for action.
  For a read-out too far in from the edge to trim, **Add a blur patch** and place it over it.
- **Moved files:** if footage or music was moved after the project was saved, the editor looks
  beside the project by itself; otherwise use **Footage > Find missing files** and choose the folder.
  Until then the preview shows a missing capture's shots as red stripes (marked red on the
  timeline too) and plays the rest, and exporting names the missing files instead of starting.
  A file put back where it was shows again by itself.
- If cuts feel off the beat, fix the tempo in Auto Edit: play the music and click
  **Tap** on each beat (four or more times), or press **Half** or **Double** if the
  edit feels twice too busy or too slow. If cuts are on the beat but the title and
  section changes land on the wrong beat of the bar, change **Bars start**.
- **The hook (teasers and loops).** A short video is kept or swiped away in its first two
  seconds, so a teaser or loop opens on the strongest moment in all your footage, with the
  hit a third of a second in. In Auto Edit: **Open on the strongest moment** turns this
  off; **Opening** picks the strongest, second or third strongest moment; **Hook words**
  shows a line of yours large at the top for the first two seconds. To test which opening
  holds viewers best, click **Make all three openings to compare**: the cut becomes
  opening A, and two more cuts (B and C) are made of the same edit with the other
  openings. Tick **Every cut** in Export to render all three. Trailers open with their
  cards and have no hook. On the command line: `autoedit --profile teaser --opening 1
  --hook-text "THIS BOSS HAS NO MERCY"`, or `--no-hook`.
- **Impact frames.** On the hardest hits of the chosen shots the picture freezes for an
  eighth of a second, punched in, shaken and flashed, with a heavy impact sound, then
  runs at double speed until it has caught up, so the shot still ends on its beat. The
  edit places a few by itself, on the hit itself (found from the capture's own sound),
  at least five seconds apart and never in a shot with slow motion. **Impact frames** in
  Auto Edit sets how many: none, a few or more (`autoedit --impacts 0`, `1` or `2`). For
  one shot: select it, put the playhead on the hit and tick **Freeze on the hit** in the
  Inspector; **Hit at**, **Freeze for** and **Punch** adjust it.
- **The music's big moment.** The program listens for where the music kicks in after a
  quieter stretch (its drop). A trailer or teaser builds up to it and starts its fast
  part exactly there, with a riser into it and the boldest transition on it. The timeline
  shows what it heard as a strip under the music: orange where the music drops, yellow
  where it builds, blue where it is quiet. If it picked the wrong moment, or the music
  has no clear drop, play the edit, stop where the music kicks in, and click **Set at
  the playhead** in Auto Edit; **Find it for me** hands the choice back. On the command
  line: `autoedit --drop 62.5` (seconds into the song). The edit
  is made again by itself when a setting changes (unless you kept or placed
  clips by hand; the program then says so, and **Generate again** applies the
  setting around them; on the simple screen the button is **Make it again**, and
  **Let go of my changes** hands every shot back). These settings are saved with
  the project, so a new project starts from the defaults.
- Several songs? Add them with **Add songs after it...** and the video changes song by itself,
  on a bar line, with the strongest stretch of each. **Change song** sets how often.
- Too much running about? Tick **Fights only**. The video comes out shorter if there is not
  enough fighting to fill it. On the command line: `autoedit --fights-only`.
- If health bars or timers are being mistaken for action, set **Not action** in Auto Edit
  (bars or corners), or mark the exact spots: click a shot, press **Draw areas...** under
  **Areas that are not action**, and drag over the picture around each one (click one to remove it).
  The edit stops judging motion there; the areas still show in the video. **Use these areas for all
  footage** copies them to every capture, and **Save as...** keeps them under a name (the game's)
  so that **Use saved areas** brings them into any other project.

The same from a terminal, for scripts:

```bash
tbr_studio new trailer.tbrproj captures/*.mp4 music.wav --artist "Artist name" --album "Album name" --trim-top 0.18
```

`--detect-hud` finds the HUD and hides it by itself. To set it by hand instead:
`--trim-top 0.18` cuts the top 18 % off every capture, which is how a HUD the game cannot hide is
kept out of the video. What trimming cannot reach without losing too much picture can be blurred
out instead: `--cover 0.90,0.865,0.10,0.115` (left, top, width, height, as fractions of the frame)
hides a read-out in the bottom-right corner, and the option can be repeated. `--ignore` takes
the same four numbers for an area that should only be left out when the editor looks for action
(a timer, a kill feed), not hidden. In the editor the
same controls are in the Inspector under **This footage, wherever it is used**.

```bash
tbr_studio autoedit trailer.tbrproj --profile trailer
```

`--cut Loop --profile loop --length 15` makes (or remakes) a cut of that name or id
beside the others, and `render --cut <id>` renders it. What you ask for (the kind,
`--length`, `--bpm`, `--bar-shift`, `--hud`, `--no-studio-card`, `--no-notice`) is saved
with the project, so the editor shows it and makes the edit again the same way; a cut
that exists is made again as it is when those options are left out. The kind and
length are each cut's own; the tempo, bar shift, HUD areas and cards are the project's,
for every cut.

```bash
tbr_studio render trailer.tbrproj trailer_vertical.mp4 --preset 9x16-1080p
```

Clips sit end to end: removing, trimming or reordering one closes the gap by itself.
Everything can be undone (Ctrl+Z, Ctrl+Shift+Z). The project is backed up every 30
seconds beside its file, and the editor offers the backup if it is newer when you
open the project again. A new project you have not saved yet is backed up too, and
if the program closes before you save it, the editor offers it back the next time
it starts. Starting a new project or opening another one with changes
not saved asks first. The editor reopens the project you worked on last, and
**File > Open recent** lists the last ten. A project you have not named takes the
name of the file you first save it as, which also names the exported videos.

| Key | Action |
| --- | --- |
| Space | Play or pause |
| Left, Right (with Shift: 10 frames) | Step one frame |
| Home, End | Start, end |
| Delete | Remove the selected clip or text |
| Ctrl+S, Ctrl+O | Save, open |
| Ctrl+Z, Ctrl+Shift+Z | Undo, redo |

Command-line options:

| Option | Meaning |
| --- | --- |
| `--doctor` | Run the system check and exit. Exit code 1 if anything failed |
| `--gpu` | With `--doctor`: also test the GPU backend with a 4K offscreen render |
| `--backend <name>` | Force a GPU backend: `auto`, `vulkan`, `metal`, `d3d11`, `d3d12`, `opengl` |
| `--root <folder>` | Folder containing `assets/` and `config/`, if it cannot be found automatically. The `TBR_STUDIO_ROOT` environment variable does the same |
| `--brand <file>` | Use a different brand profile |
| `--list-presets` | Print the output formats |
| `--screenshot <file.png>` | Open the interface, save a picture of it and exit (used by the automated build) |
| `--version`, `--help` | |

### One command, start to finish

If you just want finished files, skip the editor:

```bash
tbr_studio make captures/*.mp4 "We're Comin' For Ya.mp3" -o "out/Launch trailer" --artist "Vincent Renzo LoGiudice" --album "Titans: Blood Rage OST" --headline "WISHLIST|NOW"
```

That writes into `out/Launch trailer/`:

- one movie per shape (16:9, 9:16, 1:1, 4:5) at 1080p; add `--4k` for 4K, or pick with `--presets 16x9-2160p,9x16-1080p`
- a folder of thumbnails for YouTube, TikTok, Reels, Shorts and Instagram, and the box-art picture
- a small `.json` report beside each movie: settings, length, the measured loudness and peak, and YouTube chapter times
- a `.txt` beside each movie when the project has links or chapters: the video's description, ready to paste
- the project file, which you can open in the editor to adjust anything and export again

The game's HUD is found automatically (interface that stays put while the game moves) and kept
out of the videos: strips along the top or bottom are trimmed away, and small read-outs elsewhere
are blurred. The command prints what it did, for example `HUD: trim the top 16 %, blur 2 areas`.
Use `--keep-hud` to leave the HUD in, or `--trim-top` / `--cover` to set it by hand.

`--profile teaser` makes a 20-second cut and `--profile loop` a 12-second one; `--seed 2` gives a
different edit of the same material, and `--variations 3` makes three different edits in one go
(`_v01`, `_v02`, `_v03`, each with its own project file); `--draft` encodes quickly for a first look. If one format
fails the others are still rendered, and the command exits with an error code.

### Thumbnails and covers

Every export from the editor also makes a set of thumbnails in `<prefix>_<project>_thumbnails_v01`
(uncheck **Thumbnails** in the Export panel to skip it). **View > Thumbnails...** makes and shows
them without exporting. The frames are the video's own best moments: sharp, colorful, with a blow
landing. Each set has seven different ideas:

| | Idea |
|---|---|
| A | The biggest hit, with a few large words |
| B | A close-up without words |
| C | Two moments either side of a slash |
| D | The whole fight, with the game's title |
| E | Clickbait, all in good fun: red circle, fat arrow, tilted words |
| F | Clickbait with a magnifier |
| G | The box art |

Each comes for YouTube (3840 x 2160), as a cover for TikTok, Reels and Shorts (1080 x 1920, with the
words inside the part a profile page shows), for an Instagram post (1080 x 1350) and square (1080 x 1080).

- **Words** and **Clickbait words** are saved with the project. Left empty, they come from your
  callouts and from the program's own lines.
- **Other moments** makes another set from the next best frames; **From the frame in the preview**
  uses the one you paused on. Earlier sets stay in their folders, and the arrows go back to them.
- The strips along the top and bottom, where games keep health bars and scores, are cropped away.

**Click a picture to change it.** Drag the circles, the arrow, the words or the picture behind them,
and scroll over any of them to change its size. On the right are the words of that picture alone, zoom,
brightness and color; below are other moments to use instead. The file is saved as you go. A set's
`thumbnails.json` and `moments` folder are what makes this possible: without them its pictures can
only be looked at. (The box art is changed in the Brand tab.)

**Save this frame** next to the Export button writes the frame under the playhead as a full-size
PNG, for posters and store pages.

### The box-art thumbnail

It shows the game as a classic big-box PC release, built from the brand profile: the game's key art on the cover, the title on
the spine, the studio logo and name, and the brand colors behind it.

![The box-art thumbnail](docs/images/thumbnail.jpg)

From a terminal:

```bash
tbr_studio thumbnail thumbnail.png --headline "WISHLIST|NOW"
```

```bash
tbr_studio thumbnail cover_vertical.png --size 1080x1920 --headline "OUT NOW"
```

In a tall picture the headline goes under the box instead of beside it.

Text and logos in the videos stay clear of the buttons and captions that TikTok, Reels and Shorts
draw over a video. Those margins are in `config/safe_zones.json`; edit that file if a platform
changes its layout.

## 6. Build from a terminal

With the environment variable from section 2.2 set:

```bash
cmake --preset debug
```

```bash
cmake --build --preset debug
```

```bash
ctest --preset debug
```

Use `release` in place of `debug` for an optimized build. On Windows run these from
the **x64 Native Tools Command Prompt for VS 2022** so that the compiler is on the path.

Build options, passed as `-D<name>=<value>` when configuring:

| Option | Default | Meaning |
| --- | --- | --- |
| `TBR_BUILD_TESTS` | `ON` | Build the unit tests |
| `TBR_WARNINGS_AS_ERRORS` | `OFF` | Fail the build on any warning in the studio's own code |
| `VCPKG_MANIFEST_NO_DEFAULT_FEATURES` | `OFF` | Set `ON` to build without x264 (see below) and, on Linux, without D-Bus (then add `-DVCPKG_MANIFEST_FEATURES=x264` to keep x264) |
| `VCPKG_MANIFEST_FEATURES` | | Set to `vaapi` on Linux to add VAAPI hardware encoding (also needs `libva-dev`) |

## 7. Add your logos and brand settings

The global brand profile is `brand_config.json` in your preferences folder
(on Linux `~/.local/share/Squashed Bug Games/TBR Trailer Studio/`, on Windows
`%APPDATA%\Squashed Bug Games\TBR Trailer Studio\`, on macOS
`~/Library/Application Support/Squashed Bug Games/TBR Trailer Studio/`). The first
time the program runs it copies the one that comes with it,
[`config/brand_config.json`](config/brand_config.json), so your brand is kept apart
from the program: a new version, or a program folder you cannot write to, leaves
it as it is. `--brand <file>` uses another profile instead. It holds the studio and
game names, logo paths, calls to action, feature callouts, platform badges,
colors, fonts and end-card settings. Paths in it are relative to the file, and a
file that comes with the program is written as `{app}/assets/...`, so it is still
found after the program moves or updates. The program validates it on load and names the exact key when something
is wrong.

Everything in it can be changed in the editor's **Brand** tab, with no file
editing: names, tagline, logo and key-art pictures, the four colors, the
fonts (titles, callouts, text), a color grade (`.cube`) and its strength, calls to action, feature callouts, platform
badges and their pictures, the legal line, and what exported file names start
with. Press **Choose...** to import any file from anywhere on the computer.
Changes show in the preview at once and are saved as you go.

A logo can move: choose a video with transparency (WebM VP8 or VP9 with alpha,
QuickTime ProRes 4444, Animation or PNG, an animated GIF or APNG) instead of a picture.
On the studio card, the title card and the end card it plays once from where the
card starts and then stays on its last frame; small in a corner, or as a picture placed
with **Add picture...**, it plays round and round. Where a still is needed (the box-art
thumbnail) its last frame is used, where an animated logo has settled.

At the top of the tab, **All projects** changes the profile every project uses,
and **This project only** keeps the change in the open project: a studio with
two games can give each project its own title, colors, logo or notice. Only
what differs from the profile is saved in the project (as `brand`; see
[the project format](docs/PROJECT_FORMAT.md)), so later changes to the profile
still reach it. The tab names what the project has its own of, and **Use the
brand profile for everything** forgets those values (Ctrl+Z brings them back).
Exports, the box-art thumbnail and the command line (`autoedit`, `render`,
`thumbnail --project <file>`) all use the project's own values.

On the simple screen the same settings are behind two buttons:

- **Cards and text...**: the opening studio card (on or off, logo, your own
  background picture), an optional content notice before it (your words, such
  as "Contains intense violence and blood", and your game's rating picture;
  `autoedit --no-notice` leaves it out), the music credit (song, artist, album), the text cards
  shown between shots, and the end card (on or off, how long it holds, the call
  to action, key art, your own background picture, legal line). **Show in
  preview** jumps to the card being changed.
  **Edit** beside a text card changes when it shows, for how long, where, how
  big and how it arrives. Texts you added on the timeline are listed under the
  cards, and clicking a text in the preview opens it.
- **Look and sound...**: everything in the Brand tab, including **Backgrounds**
  (pictures behind the end card and the studio card) and **Stock sounds** (your
  own whooshes, impacts and risers, used by every project).

Nothing about one particular game is built into the program. To use it for
another game, change the names and pictures in the Brand tab (or pass
`--brand another_profile.json`). Exported files start with the game's initials
("Titans: Blood Rage" gives `TBR_...`) unless you set your own prefix.

Run `tbr_studio --doctor` to check a profile from a terminal.

### Your own output formats

The list of formats is [`config/formats.json`](config/formats.json). Add an entry
and it appears in the editor, in `--list-presets` and in `make`:

```json
{ "id": "21x9-banner", "label": "21:9 Banner", "width": 2560, "height": 1080, "platforms": "Steam library" }
```

Widths and heights must be even numbers from 16 to 8192. Text margins and
framing follow the nearest standard shape (16:9, 9:16, 1:1 or 4:5).

### How the sound is mixed

- **Every song at one level.** A finished master and a rough mix can differ by ten
  decibels. The program measures your song and brings it to one level first, so hits
  and game sound sit the same against any song. **Music level** is on top of that.
- **Effects in stereo.** A whip pan's whoosh travels the way the picture does; a zoom's
  opens from the middle outward; a riser starts as a point and opens until it is all
  around, then stops a breath before the hit; an impact lands in the middle and rings
  out wide. Impacts come in four kinds (a boom, a slam, a ring of metal, a crunch) and
  all can be heard on a phone. Bass stays in the middle, and nothing is lost on one
  speaker. Select an effect to choose its movement yourself (**In stereo**:
  a whoosh can travel either way or open outward; an impact or riser is wide, or stays in the middle).
- **The music steps aside for hits only**, by 3 dB, and is back in a fifth of a second,
  so the music after a hit (the drop above all) is at full level.
- **Your game's blows, not its music.** Most captures have the game's own music in them,
  which would fight the trailer's song. Each shot's own sound opens up around its blow
  and stays low the rest of the time. If you record with the game's music off, untick
  **Game sound: bring out the hits only** in the Inspector (nothing selected).
- **A voice-over** lowers the music by 12 dB while it speaks; **How far** changes that.
- On export the whole mix is brought to -14 LUFS with peaks under -1 dBTP, which is what
  YouTube, TikTok and Steam play at. The preview plays at about the same level.

### Your own sound effects

The whooshes, impacts and risers are made by the program, so nothing has to be
supplied. To use your own recordings (WAV, MP3, OGG, FLAC, M4A, any file names):

- **In the editor:** with nothing selected, the Inspector has a **Sound effects**
  section. Press **Add a whoosh...**, **Add an impact...** or **Add a riser...**
  and choose one file or several. They are kept with the project.
- **From a terminal:** `--sound riser=my_build_up.wav` on `new` or `make`, as often
  as needed.
- **For every project, in the editor:** **Look and sound...** (or the Brand tab)
  has **Stock sounds**: **Add whooshes...**, **Add impacts...**, **Add risers...**.
  They are saved in the brand profile. A project's own sounds come first, then
  these, then the `assets/sfx/` folder, then the built-in sound.
- **For every project, by folder:** put files in `assets/sfx/` with names starting with
  `whoosh`, `impact` or `riser`. A project's own sounds win over these.

Nothing else is needed. Silence at the ends is cut off, the level is matched to
the rest of the mix, and each sound is lined up for its job: a whoosh's loudest
moment lands on the cut, an impact starts on it, and a riser ends on it. With
several files of one kind, the edit varies between them. A kind with no files
keeps the built-in sound, and a file that cannot be read is skipped with a
warning in the export report. Only use sounds you have the rights to.

The bundled fonts and their licenses are described in
[`assets/fonts/README.md`](assets/fonts/README.md). All are under the SIL Open Font
License, which permits commercial use in trailers and advertising.

## 8. Troubleshooting

**The `.tbr_cache` folder beside a project is large.** It holds what the automatic
editor learned from each capture, plus small grey copies of its pictures (at most
about 8 MB a minute of footage) so that a change to the areas that are not action
is judged again in seconds instead of watching the footage again. It never grows
past 4 GB, letting the captures used longest ago go first, and it is safe to delete
at any time: it is rebuilt when needed.

**"vcpkg was not found".**
The environment variable is not visible to CMake. Check it in a new terminal
(`echo $VCPKG_ROOT`, or `echo %TBR_VCPKG_ROOT%` on Windows) and restart CLion completely; an IDE that was
already open keeps its old environment. Then **Tools > CMake > Reset Cache and
Reload Project**.

**"...is not a git checkout of vcpkg".** On Windows, `VCPKG_ROOT` has been replaced by
Visual Studio's bundled vcpkg. Set `TBR_VCPKG_ROOT` to your own checkout as described
in [section 2.2](#22-tell-the-project-where-vcpkg-is).

**A package fails to build during configure.** vcpkg prints the path of a log file.
The cause is nearly always a missing system tool or development package; compare
with the lists in [section 1](#1-install-the-build-tools). On Linux, SDL3 failing
means an X11 or Wayland development package is missing.

**"no version database entry" or an unknown baseline.** Your vcpkg checkout is older
than the versions this project pins. Run `git pull` in the vcpkg folder.

**Where do the built libraries go, and how do I reclaim the space?**
Installed copies are in `build/vcpkg_installed/` (shared by all presets; safe to
delete, restored from cache in seconds). The cache itself is per user:
`%LOCALAPPDATA%\vcpkg\archives` on Windows, `~/.cache/vcpkg/archives` elsewhere.
Build scratch space is `buildtrees/` inside the vcpkg folder and can be deleted
at any time.

**Building without x264.** x264 is GPL. That affects only redistribution of the built
program, never the videos it makes (details in
[docs/REQUIREMENTS.md](docs/REQUIREMENTS.md#3-technology-stack)). To leave it out,
configure with `-DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON`. The system check then
reports a warning and exports will use the GPU vendor's encoder.

**The window opens but is blank, or the program exits at start.** Run
`tbr_studio --doctor --gpu` and read the GPU section. Try another backend, for
example `--backend opengl` or `--backend vulkan`. On Linux, the Vulkan backend
needs a working Vulkan driver (`vulkaninfo` from `vulkan-tools` should list your GPU).

**Something went wrong and you want to report it.** Every run of the program writes a
log file: the command, the settings of each export, its warnings and how it ended.
**File > Show log files** opens the folder (`tbr_studio --doctor` prints this run's
file). It is `logs` in the program's settings folder: on Linux
`~/.local/share/Squashed Bug Games/TBR Trailer Studio/logs`, on macOS
`~/Library/Application Support/Squashed Bug Games/TBR Trailer Studio/logs`, on Windows
`%APPDATA%\Squashed Bug Games\TBR Trailer Studio\logs`. The newest 30 are kept; an
export writes one of its own, named `render-` and the time it started.

**An export fails with "not enough free disk space".** Before writing a movie, the
program works out the most it is likely to take (about 37 Mbit/s for 1080p at 60
frames per second in H.264, about 260 Mbit/s for ProRes) and stops if the drive has
less free. Free some space, or press **Change...** next to "To:" in the Export
section to write to another drive.

**Changing library versions.** Versions are pinned by `"builtin-baseline"` in
`vcpkg.json`, a vcpkg commit. To move every library forward together, run
`vcpkg x-update-baseline` in the project folder and rebuild. The two Dear ImGui
platform files in `third_party/imgui_backends/` must then be replaced with the ones
from the matching ImGui release (`backends/imgui_impl_sdl3.h` and `.cpp`, docking
branch); they refuse to compile against a different version.

## 9. Third-party libraries

| Library | Used for | License |
| --- | --- | --- |
| FFmpeg | Reading and writing video and audio | LGPL 2.1+ |
| dav1d | AV1 decoding (newer OBS and GPU recordings) | BSD 2-clause |
| x264 | H.264 software encoding (optional, on by default) | GPL 2+ |
| bgfx, bx, bimg | GPU rendering on Metal, Direct3D, Vulkan, OpenGL | BSD 2-clause |
| SDL3 | Window and input | zlib |
| Dear ImGui, ImPlot | Interface | MIT |
| FreeType, HarfBuzz | Text rendering and shaping | FreeType License, MIT |
| KissFFT | Spectral analysis | BSD 3-clause |
| libebur128 | Loudness measurement | MIT |
| whisper.cpp, ggml | Dev log captions: speech to words, on this computer | MIT |
| miniaudio | Audio preview output | MIT-0 |
| nlohmann-json | Project and settings files | MIT |
| zlib | Packing the footage pictures kept for re-scoring | zlib |
| CLI11 | Command line | BSD 3-clause |
| Catch2 | Tests | BSL 1.0 |

`third_party/imgui_backends/` holds Dear ImGui's SDL3 platform files (MIT), kept in
the repository because vcpkg's packaging of them would add about 35 unneeded Linux
audio packages to the build. `vcpkg-overlays/ggml/` is vcpkg's ggml port with one
change: x86 builds use AVX2, without which speech recognition is several times slower.

## 10. Repository layout

```
CMakeLists.txt, CMakePresets.json   build description and the presets CLion reads
vcpkg.json                          third-party libraries, pinned
cmake/TbrShaders.cmake              compiles and embeds shaders at build time
docs/REQUIREMENTS.md                requirements, design decisions, milestones, open questions
docs/reports/                       status reports (latest: wrapup-2026-12-18.md)
config/brand_config.json            brand profile copied to your preferences folder on first run
assets/fonts/                       bundled fonts (SIL Open Font License)
assets/brand/                       your logos go here
assets/luts/                        color grades (.cube): Arcade Punch, Gritty Metal; add your own
assets/sfx/                         your own sound effects (optional)
shaders/                            bgfx shader sources
src/core/                           exact time, output formats, brand profile, logging
.github/workflows/ci.yml            builds and tests on Linux, Windows and macOS
src/media/                          FFmpeg: probe, decode, conform, encode, transcode
src/graphics/                       text rasterizing (FreeType + HarfBuzz)
src/render/                         GPU device, compositor, project renderer
src/ui/                             Dear ImGui renderer for bgfx
src/audio/                          preview sound output
src/analysis/                       beat tracking, footage scoring
src/editor/                         the automatic editor
src/app/                            entry point, editor, export queue, system check
src/platform/                       locating resources at run time
third_party/imgui_backends/         Dear ImGui SDL3 platform files
tests/                              unit tests
```
