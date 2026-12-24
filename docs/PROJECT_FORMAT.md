# Project files (`.tbrproj`)

A project is one JSON file. It is the single source of truth for an edit: the
automatic editor writes it, the interface changes it, and the renderer reads it.
It can also be written by hand, which is how the renderer is exercised until the
timeline editor exists.

The loader checks everything and reports the exact location of a mistake, for
example `cuts[0].clips[1] starts at frame 5, before the previous clip ends at frame 10`.

## Units

- **Timeline positions and lengths are whole frames** of the project's frame rate
  (`timeline_frame`, `duration_frames`).
- **Positions inside a source file are ticks** (`source_in_ticks`): 705,600,000
  ticks per second. Sources have their own frame rates, so frames would be ambiguous.
  One second is `705600000`; one frame at 60 fps is `11760000`.
- **File paths** are relative to the project file, so a project folder can be moved.

## Example

```json
{
  "schema_version": 2,
  "mode": "trailer",
  "name": "Launch trailer",
  "frame_rate": [60, 1],
  "seed": 1,
  "mix": { "game_sound_gain_db": 0, "effects_gain_db": 0 },
  "music": { "file": "music/theme.wav", "gain_db": 0, "in_ticks": 0 },
  "sources": [
    { "id": "boss", "file": "captures/boss.mp4", "pixel_art": true, "hud_crop": 1.05 }
  ],
  "cuts": [{
    "id": "main",
    "name": "Trailer",
    "clips": [
      { "id": "c1", "source": "boss", "source_in_ticks": 8467200000,
        "timeline_frame": 0, "duration_frames": 90,
        "game_audio_gain_db": -12,
        "framing": {
          "9:16": { "mode": "fill", "center_x": 0.6 },
          "1:1":  { "mode": "blur_fit", "zoom": 1.2 }
        } }
    ],
    "overlays": [
      { "id": "t1", "kind": "text", "text": "BRUTAL 2.5D COMBAT", "style": "callout",
        "anchor": "bottom", "timeline_frame": 20, "duration_frames": 60 }
    ],
    "end_card": { "enabled": true, "duration_frames": 210, "call_to_action": -1 }
  }]
}
```

Render it:

```bash
tbr_studio render trailer.tbrproj trailer_vertical.mp4 --preset 9x16-1080p
```

```bash
tbr_studio render trailer.tbrproj frame.png --preset 16x9-2160p --still 45
```

## Reference

### Top level

| Key | Meaning | Default |
| --- | --- | --- |
| `schema_version` | `1` or `2`. Required. Files are written as `2`; a version 1 file loads as a trailer | |
| `name` | Shown in the interface | `"Untitled"` |
| `mode` | What the project makes: `trailer` (shots picked from all the footage), `spotlight` (a character's moves, from clips marked by hand; see below) or `devlog` (a narrated recording, edited; see [Dev log](#dev-log)) | `trailer` |
| `links` | Web addresses for the end card: a list of `{"label", "url", "qr"}`, at most 8. `qr` (true or false) shows the link as a QR code: the first two such links, beside the title in landscape and under the button in a square frame. A 9:16 video shows the short address of the first two links and "Link in description" instead. An address without `https://` gets it in the code. A link with an empty `url` is kept but not shown | none |
| `spotlight` | The character spotlight (see below). Written for spotlight projects, or when set | |
| `devlog` | The dev log (see below). Written for dev log projects, or when set | |
| `frame_rate` | `[numerator, denominator]`: `[60, 1]`, `[30, 1]`, `[60000, 1001]`, ... | `[60, 1]` |
| `seed` | Seed for the automatic editor | `1` |
| `mix` | `game_sound_gain_db`, `effects_gain_db` and `sounds_gain_db` (-96 to 24): overall levels for the captures' own sound, for the trailer effects and for your own sounds on the timeline, on top of each item's own level. `game_hits_only` (on unless `false`): of the captures' own sound, bring out each shot's blow and keep the rest low, since most captures carry the game's music; it applies only when the project has a song. `mute_music`, `mute_game_sound`, `mute_effects`, `mute_sounds` (true or false) silence a part, in exports too | `0` each, nothing muted |
| `music` | `file`, `gain_db`, `in_ticks` (where in the track the edit starts), and `credit`: `{"show", "title", "artist", "album"}`, shown in the bottom-left corner for five seconds near the start (each later song gets its own as it takes over). Also `then`, `crossfade_seconds` and `plan`: see [Several songs](#several-songs) | none |
| `auto_edit` | How the automatic edit is made for this project: `kind` (0 teaser, 1 trailer, 2 loop), `fights_only` (written when true: leave out everything but fights), `song_seconds` (with several songs in a trailer, how long each plays: -1, the default when left out, shares the video evenly, 0 plays each to its end), `seconds` (length, up to 82800; 0 = usual for the kind, -1 = no limit: as long as the footage lasts), `ignore_hud` (parts of the screen not judged as action: 0 none, 1 bars at top and bottom, 2 corners), `bpm` (0 = found from the music), `bar_shift` (0 to 3 beats), `studio_card` (open with the studio card), `hide_hud` (find the game's fixed interface and trim or blur it), `notice` (open with the brand's content notice, when the brand has one), `impacts` (impact frames on the hardest hits: 0 none, 1 a few, 2 more), `camera` (camera moves: 0 none, 1 some shots, 2 most), `effects` (effects over shots: 0 none, 1 a few on the hardest hits, 2 more, of every kind), `hook` (teasers and loops open on the strongest moment of the footage; on unless `false`), `hook_text` (words shown large at the top over the first two seconds of a hooked edit; left out when empty), `opening` (which moment the hook opens on: 0 the strongest, 1 the second, 2 the third; left out when 0), `drop` (where the music's big moment is, in seconds into the music, when placed by hand: the fast part of a trailer or teaser starts there; left out when the program finds it), `transitions` (see below). Written only when something differs from the defaults | kind 1, the rest 0, the switches on |
| `auto_edit.transitions` | The transitions the automatic edit places: `amount` (0 none, 1 a few where a new section starts, 2 some, 3 lots), `style` (`mixed`, `punchy`, `smooth`, `glitchy` or `custom`), `pick` (for `custom`: the transition type names to use, for example `["shutter", "impact"]`), `length` (0.5 to 2, times each one's usual length), `sounds` (a whoosh or an impact with each), `at_drop` (the montage, the edit's biggest moment, arrives with the style's boldest transition even when `amount` is 0). Written only when something differs from the defaults | amount 1, `mixed`, length 1, the switches on |
| `sounds` | Your own effect sounds: a list of `{"kind": "whoosh" / "impact" / "riser", "file"}`. Several of a kind are rotated through; a kind with none uses the shared folder or the built-in sound | none |
| `brand` | This project's own brand values, over the brand profile: any part of a profile (the same sections and keys as `config/brand_config.json`), for example `{"game": {"title": "Kart Chaos"}, "colors": {"primary": "#2040FF"}}`. Sections combine with the profile's; a list (calls to action, badges, sounds) replaces the profile's whole. File paths are relative to the project file. Written only when the project has its own values; `{}` is the same as none | none |
| `sources` | The capture files | |
| `cuts` | The edits, at most 16. A project can hold several, for example a trailer and a short loop; with several, each has its own `timing` (see [Several cuts](#several-cuts)) | |

### Source

| Key | Meaning | Default |
| --- | --- | --- |
| `id` | Name used by clips. Required, unique | |
| `file` | The capture. Required | |
| `pixel_art` | Scale with the pixel-sharp filter | `false` |
| `hud_crop` | 1.0 to 1.15: enlarge to push edge-of-screen interface out of frame | `1.0` |
| `trim` | `{"top", "bottom", "left", "right"}`, each 0 to 0.35: strips to cut from the capture's edges, to hide a HUD. The rest is enlarged to fill the frame | none |
| `covers` | Up to 8 areas to blur out, each `{"x", "y", "width", "height"}` as fractions of the capture measured from its top-left corner. For interface elements too far in from the edge to trim | none |
| `ignore` | Up to 8 areas that are not action (a health bar that flashes, a timer, a kill feed, a webcam), each `{"x", "y", "width", "height"}` like `covers`. The automatic edit does not judge motion there; they still show in the video. Written only when there are areas | none |
| `marks` | Up to 64 parts marked by hand, each `{"kind", "in_ticks", "out_ticks"}` in the capture's own time. `kind` is `never` (the automatic edit leaves it out: a bug, a spoiler, a loading screen), `must` (the automatic edit puts all of it in, on one of its strongest shots after the opening cards, even if it looks calm) or `allow` (the automatic edit may use it although it skips it as still or dark; not forced in). Marks outrank the edit's own scores; a part that cannot fit is reported. Written only when there are marks | none |
| `color_matrix` | `auto`, `bt709`, `bt601`: override what the file says | `auto` |
| `color_range` | `auto`, `limited`, `full` | `auto` |

### Several cuts

With more than one cut, each cut has a `timing` object with what it has its own of,
so a trailer and a loop of the same footage can start the music in different places:

| Key | Meaning | Default |
| --- | --- | --- |
| `music_in_ticks` | Where in the music this cut starts (as `music.in_ticks`) | `music.in_ticks` |
| `music_plan` | How the songs are joined for this cut (as `music.plan`) | `music.plan` |
| `seed` | The version of the automatic edit (as `seed`) | `seed` |
| `kind` | The kind of edit: 0 teaser, 1 trailer, 2 loop (as `auto_edit.kind`) | `auto_edit.kind` |
| `seconds` | Its length; 0 = usual for the kind (as `auto_edit.seconds`) | `auto_edit.seconds` |
| `opening` | Which moment a teaser or loop opens on: 0 the strongest, 1 the second, 2 the third (as `auto_edit.opening`). Always written | `auto_edit.opening` |


The file's own `music.in_ticks`, `music.plan`, `seed` and `auto_edit` are the first
cut's, so older programs open the file as its first cut. With a single cut `timing` is
not written, and is ignored if present.

A cut also has `hand_edited` (written when true): shots in it were changed, moved or
taken out by hand since the edit was made, so the editor does not make the edit again
by itself when a setting changes.

### Clip

Clips must be in timeline order and must not overlap. Gaps are black.

| Key | Meaning | Default |
| --- | --- | --- |
| `id` | Required, unique within the cut | |
| `source` | A source `id`. Required | |
| `source_in_ticks` | Where in the source the clip starts | `0` |
| `timeline_frame` | First frame on the timeline. Required | |
| `duration_frames` | Length. Required, at least 1 | |
| `speed` | 0.1 to 8. Below 1 is slow motion; frames are repeated, never blended | `1.0` |
| `game_audio_gain_db` | Level of the capture's own sound | `-12` |
| `game_audio_muted` | | `false` |
| `muted_for_speed` | Written for a muted clip that is slowed, sped up or in slow motion: `true` when that is what muted it (it was heard before), so its sound comes back when it plays at normal speed again; `false` when the mute was chosen and stays. Left out of a file from before 0.8.1: a muted clip in slow motion is then taken as muted for it | |
| `locked` | Kept when the automatic editor re-rolls | `false` |
| `transition` | `{"type": ..., "frames": ...}`: how the clip arrives. Types: `cut`, `whip_left`, `whip_right`, `whip_up`, `whip_down`, `zoom_punch`, `flash`, `glitch`, `dip_to_black`, `slash_wipe`, `shake`, `rgb_split`, `hit_stop`, `zoom_through`, `color_flash` (in the brand's accent color), `dip_to_white`, `strobe`, `shutter`, `blinds`, `drop_in`, `impact`, `spin`, `warp_speed`, `pixelate`, `shockwave`, `tape_glitch`, `swirl`, `seamless_slide`, `light_leak`, `shatter`, `splatter`, `tv_off`. `frames` is the whole length across the cut and must be 0 for `cut` | cut |
| `ramp` | `{"enabled", "slow_at_frame", "slow_frames", "slow_speed", "lead_speed"}`: runs at `lead_speed` (default 1.5) up to a slow section of `slow_frames` centered on `slow_at_frame` (frames from the clip's start) at `slow_speed` (default 0.4), then at normal speed. Speeds blend over six frames | off |
| `impact` | An impact frame, `{"at_frame", "hold_frames", "strength"}`: at `at_frame` (frames from the clip's start) the picture freezes for `hold_frames` (1 to 120), punched in, shaken and flashed by `strength` (0.25 to 2, default 1), then plays at double speed for as long again, so the clip ends where it would have. Cut short when the clip ends sooner; ignored when `at_frame` is past the clip's end. Left out when the clip has none | none |
| `camera` | A camera move, `{"move", "strength"}`. Moves: `follow` (up close on the hero), `push_in`, `pull_out`, `snap_zoom` (onto the blow), `step_zoom`, `sweep_in`, `tilt`, `handheld`. `strength` is 0.25 to 2 (default 1). It looks where the clip's `framing` for that shape does; a 16:9 clip with none of its own uses the 1:1 one's. Left out when the camera is still | none |
| `look` | An effect over the shot, `{"effect", "strength"}`. Effects: `speed_lines`, `rage_edges` (the edges glow in the accent color), `shockwave` (from the blow), `old_tape`, `comic`, `one_color` (black and white but for colors near the accent). `strength` is 0.25 to 2 (default 1). Left out when there is none | none |
| `hit_frame` | Where the blow of the shot is heard, in frames from its start, as the automatic edit found it from the capture's sound (counted in the clip's own sound, which plays at normal speed whatever the picture's speed). With `mix.game_hits_only` the clip's own sound opens up around it (8 dB up for a fifth of a second) and stays 18 dB down elsewhere. A value past the clip's end means the blow was trimmed away: the clip stays low throughout. So does a negative one, for a blow trimmed off the start: `-1 - k` is a blow `k` frames before the clip starts (`-1` itself is never written). Left out when not known: the clip then plays at its level throughout | none |
| `framing` | Per output shape: keys `"16:9"`, `"9:16"`, `"1:1"`, `"4:5"` | fill, centered |

Framing:

| Key | Meaning | Default |
| --- | --- | --- |
| `mode` | `fill` (crop to fill), `blur_fit` (whole picture over a blurred copy), `fit` (whole picture over black) | `fill` |
| `center_x`, `center_y` | 0 to 1: which part of the picture the crop is centered on | `0.5` |
| `follow_x` | The crop following a subject: a list of positions across the picture (0 to 1), one for every sixth frame of the clip from its first frame. The crop glides between them. When present it replaces `center_x` | none |
| `keys` | Places set by hand, at most 64, as `[frame, x]` pairs in frame order (frames from the clip's first frame, `x` 0 to 1). Without `follow_x` the crop pans from one place to the next, eased, and holds before the first and after the last; with it, each place moves the followed path to pass through it, the correction easing between places | none |
| `zoom` | 1 to 8: crop further in | `1.0` |

A source within 0.2 % of the project's frame rate (59.94 fps in a 60 fps project) is
played frame for frame, so no frame is repeated.

### Overlay

| Key | Meaning | Default |
| --- | --- | --- |
| `id` | Required, unique within the cut | |
| `kind` | `text`, `game_logo`, `studio_logo`, `studio_card` (the studio logo filling the frame), `picture` (any image file, named in `file`; a moving one, such as a WebM with transparency or a GIF, plays round and round), `title_card` (the game's logo slamming in large over darkened footage), `character_card` (a spotlight's character reveal: the portrait in `file`, the name in `text`, the spotlight's subtitle), `move_name` (a move's name as a lower third, in `text`), `chapter_card` (a dev log chapter: "CHAPTER N" over the title in `text`, on a band in the brand color), `progress_bar` (a thin bar along the bottom that fills as the overlay runs, marked where the cut's chapters start), `captions` (the dev log's words as they are spoken, a short phrase at a time with the word being said in the brand color; shown only while the recording's voice plays), `notice` (the brand profile's content notice and rating picture over black; placed first, before the studio card) | `text` |
| `file` | For `picture` and `character_card`: the image, relative to the project | none |
| `text` | For `text` and `move_name` (required), and `character_card`. `\n` starts a new line | |
| `style` | `title` (display font, outlined), `callout`, `small` | `callout` |
| `anchor` | `top_left`, `top`, `top_right`, `left`, `center`, `right`, `bottom_left`, `bottom`, `bottom_right` | `bottom` |
| `scale` | Multiplier on the style's size | `1.0` |
| `per_shape` | Its own place in some output shapes: `{"9:16": {"anchor": "top", "scale": 0.7}}`. Keys are `16:9`, `9:16`, `1:1`, `4:5`; a missing `anchor` or `scale` keeps the usual one. Written only when some shape has its own place | none |
| `animation` | `auto` (titles slam, callouts rise, small text fades), `fade`, `slam`, `rise`, `glitch` (torn into place), `wipe` (uncovered left to right), `letters` (one letter after another, each rising into place) | `auto` |
| `timeline_frame`, `duration_frames` | Required | |
| `locked` | | `false` |

Fonts and colors come from the brand profile. Sizes are relative to the frame's
shorter side, so a layout is the same in every format and at every resolution. Text
that is wider than the safe area is shrunk to fit. Overlays fade in and out over
0.15 s. A logo overlay whose image is missing falls back to the name as text.

### Sound effect

Listed under `sound_effects` in a cut. Each plays one of the project's own `sounds` of
its kind if there are any, and otherwise a sound synthesized by the program.

| Key | Meaning | Default |
| --- | --- | --- |
| `id` | Required, unique within the cut | |
| `kind` | `whoosh` (centered on its frame), `impact` (starts on its frame), `riser` (ends on its frame) | `impact` |
| `timeline_frame` | The moment the effect is aimed at. Required | |
| `gain_db` | Level | `0` |
| `locked` | Kept when the automatic editor re-rolls | `false` |
| `motion` | How a built-in sound moves between the speakers: `auto`, `left_to_right`, `right_to_left`, `outward` (opens from the middle to both sides) or `center`. The automatic edit sets it from the transition, so a whip pan's whoosh travels the way the picture does. Left out when `auto` | `auto` |

Every song is first brought to one level (about -16 LUFS, by at most 12 dB either
way), so the balance between music, game sound and effects does not depend on how
loud the song's file is; `music.gain_db` is on top of that. On export the whole
sound track is normalized to -14 LUFS with a true-peak ceiling of -1 dBTP. Music
steps aside by up to 3 dB for the first moment of an impact (not for whooshes or
risers) and is back within a fifth of a second. It fades over the last second and
a half, except in a loop with no end card, which runs straight into its own start.

### Several songs

`music.then` lists songs that follow the first, as `{"file", "title", "artist", "album"}`,
at most 16. The last three are for the credit shown when the song is first heard; without
them it has the file's name and the first song's artist and album. The
automatic editor joins them on bar lines: each song plays until a bar of it ends,
and the next starts there on its first downbeat, so the beat carries on. The last
song loops the same way for as long as the video runs; a spotlight loops even a
single song when the video outlasts it. Where two songs join, the incoming one fades
in over `music.crossfade_seconds` (0 to 4, default `0.5`) on what leads up to its
downbeat, and the outgoing one fades out over the same time after it.

How the songs were joined is written as `music.plan`: a list of pieces
`{"track", "source_in_ticks", "at_ticks", "length_ticks"}`, end to end from zero.
`track` is 0 for `music.file`, 1 for the first song in `then`, and so on;
`source_in_ticks` is where in that song the piece starts, and `at_ticks` where in the
joined music. `music.in_ticks` then counts in the joined music. Without a plan the
first song plays as it is. Changing the songs clears the plan until the next
automatic edit.

### Chapters

A cut may list `chapters`: `{"title", "frame"}` in timeline order, at most 100. A
spotlight writes its intro and each move; a dev log its intro and each chapter.
Every export lists them all in its report (`chapters`: title, seconds and clock
time), as YouTube chapter times (`youtube_chapters`), and writes a `.txt` beside the
movie with the links and the chapters, ready to paste as the video's description.
YouTube needs the first chapter at 0:00, at least three, each at least ten seconds
long; closer ones are merged into the one before.

### Sound on the timeline

Listed under `audio_clips` in a cut: any sound file of your own (a voice-over, a
stinger, a one-off effect, a dev log's voice), played at normal speed from
`source_in_ticks`. They may overlap each other. At most 4000 in a cut. Pieces of
the same file that follow on in time and in the file play as one, with no fade
between them.

| Key | Meaning | Default |
| --- | --- | --- |
| `id` | Required, unique within the cut | |
| `file` | The sound file, relative to the project. Required | |
| `timeline_frame` | Where it starts | `0` |
| `duration_frames` | How much of the file is played. Required, at least 1 | |
| `gain_db` | Level, -60 to 24 | `0` |
| `source_in_ticks` | Where in the file it starts | `0` |
| `duck_music` | Lower the music while it plays | `true` |
| `duck_db` | How far the music drops while it is heard, 0 to 40 (the editor gives a new sound 12). In a dev log the music is instead set this far below the voice while it speaks, 12 dB closer in its pauses, and level with it on the cards | `6` |

### Spotlight

A character spotlight opens on the strongest moment (the cold open), then the
studio card if wanted, the game's title, the character's reveal, and then each move
in order, its name shown as it begins. Cuts fall on the music: at cut speed 1 once a
bar, 2 every two beats, 4 every beat, 0.5 every two bars. Each cut goes to the
move's next clip and picks it up where it left off, until every clip has played in
full; a clip shorter than its shot is held with slow motion. Every move starts on a
bar line, so the length comes from the moves. Build it with `tbr_studio autoedit`
or the Automatic edit button.

| Key | Meaning | Default |
| --- | --- | --- |
| `character` | The character's name, as shown | `""` |
| `subtitle` | A line under the name: a style, a role | `""` |
| `portrait` | The character's picture, relative to the project: a PNG cut-out with transparency, or any picture | none |
| `portrait_opacity` | How solid the portrait is, 0.2 to 1 | `0.85` |
| `reveal` | How the character is introduced: `slash`, `strip`, `freeze`, `torn` | `slash` |
| `beat_sync` | `true`: cut on the beats; `false`: each clip plays whole, at normal speed, and cuts fall where clips begin and end | `true` |
| `cut_speed` | `0.5`, `1`, `2` or `4` cuts per bar | `1` |
| `cold_open` | Open on the strongest moment, before the title | `true` |
| `intensity` | `calm` (flashes and zooms between moves), `punchy` (slashes, whips, hit-stops between moves), `wild` (harder, with shakes and color splits on bar lines inside moves too) | `punchy` |
| `end_card_seconds` | How long the end card holds, 1 to 30 seconds. 7 or more gives viewers time to scan a QR code | `8` |
| `look` | `clean` (the game's own colors, names rise), `metal` (darker, colder, names slam), `arcade` (stronger color, names glitch) | `clean` |
| `moves` | In order: `{"id", "name", "cut_speed", "instances"}`. `cut_speed` `0` uses the spotlight's. `instances` are the clips that show the move: `{"source", "in_ticks", "out_ticks"}`, a source id and a stretch of it. At most 64 moves of 200 clips each | none |

### Dev log

A dev log keeps the voice of a narrated recording as the main sound and makes it
more engaging. It opens on a hook (three to five seconds: the stretch marked with
`hook_in_ticks` and `hook_out_ticks`, or the liveliest few seconds of talk), then
the title card with the episode's name, then the recording from its start. Every
stretch of the recording is placed as a picture clip and a voice clip (an
`audio_clips` entry) with the same start, length and in-point, so the voice stays
in step with the picture through every cut. Turning every option off gives back
the recording as it was, plus only the cards left on. Build it with
`tbr_studio autoedit` or the Make button; set it up with `tbr_studio devlog`.

| Key | Meaning | Default |
| --- | --- | --- |
| `recording` | The source id of the narrated video | the first source |
| `cutaways` | Sources to cut away to: `[{"source"}]`. Empty uses every other source | none |
| `chapters` | `{"title", "at_ticks"}` in the recording's time, in order, at most 100. Each moves to the nearest pause (within two seconds), so no word is cut. None: chapters are proposed at long pauses (1.2 s or more, at least 45 s apart) | none |
| `hook_in_ticks`, `hook_out_ticks` | The opening hook in the recording; both 0 finds it | `0` |
| `episode` | "Devlog #12": under the title on the title card, and as a lower third as the recording starts | `""` |
| `hook`, `title_card` | Open on the hook; show the title card | `true` |
| `trim_silences` | Cut pauses longer than `silence_seconds` (0.3 to 5) out of the recording, leaving less than that, with room around every word | `true`, `0.8` |
| `zoom_punches` | Push in 10 to 15 % at jump cuts (or every ten seconds of unbroken talk), at most once every eight seconds, never on a cut-away or a card | `true` |
| `use_cutaways` | Three to five seconds of the liveliest gameplay (by the footage analysis) over the voice, about every half minute, taking turns between the videos | `true` |
| `music_bed` | Play the music under the voice. `music_duck_db` (6 to 40): how far below the voice it sits while the voice is speaking | `true`, `18` |
| `chapter_cards` | A 1.75 s card at each chapter | `true` |
| `progress_bar` | A thin bar along the bottom, marked at the chapters | `true` |
| `episode_lower_third` | The episode's name as a lower third | `true` |
| `captions` | Word-by-word captions: a `captions` overlay over the whole dev log, drawn from `words` | `false` |
| `words` | The recording's words for the captions, each `[text, in_ticks, out_ticks]` in the recording's time, in order, at most 50,000. Heard on this computer by the speech model, or read from subtitles; fix any by hand | none |
| `words_from` | The recording the words were heard in, relative to the project. Words from another recording are not shown | `""` |
| `end_card_seconds` | How long the end card holds, 1 to 30 seconds | `8` |

Captions come from a whisper.cpp speech model running on this computer: nothing
is uploaded. The app downloads the English model (`ggml-base.en.bin`, 148 MB) once
when asked, into its own folder, or uses any whisper.cpp model file you choose
(larger ones hear better; other languages need a model without `.en`). The speech
model needs a processor with AVX2 on x86 (Intel since 2013, AMD since 2015); any
Arm Mac works. Subtitles made elsewhere (`.srt` or `.vtt`, timed to the recording)
can be imported instead: each line's words share its time.

### End card

Follows the last clip. Shows the game logo (or the title in the display font), the
call to action, and the studio logo or name.

| Key | Meaning | Default |
| --- | --- | --- |
| `enabled` | | `true` |
| `duration_frames` | | `210` |
| `call_to_action` | Index into the brand profile's list; `-1` uses its default | `-1` |
