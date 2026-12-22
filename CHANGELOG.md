# Changelog

## 0.7.0

New:
- The edit follows the music's drop. The program now hears the parts of a song (quiet, build-up, drop) and a trailer or teaser builds up to a drop and starts its fast part exactly on it, with a riser into it and the boldest transition on it. The timeline shows the parts as a strip under the music. If it picks the wrong moment, stop the playhead where the music kicks in and click **Set at the playhead** in Auto Edit (`autoedit --drop` on the command line).
- Impact frames. On the hardest hits the picture freezes for a moment, punched in, shaken and flashed, with a heavy impact sound, then snaps back up to speed, the way fighting-game trailers land a blow. The automatic edit places a few by itself, exactly on the hit (it listens to the capture's sound to find it). Choose none, a few or more with **Impact frames** in Auto Edit (`autoedit --impacts`), and give any shot one, move it or take it away with **Freeze on the hit** in the Inspector.
- A hook for short videos. A teaser or loop now opens on the strongest moment in all your footage, its hit landing a third of a second in (and frozen as an impact frame), because viewers of short videos decide in the first two seconds whether to keep watching. **Hook words** puts a line of your own large at the top for those two seconds, whole on the very first frame. **Make all three openings to compare** makes two more cuts of the same edit, each opening on a different moment, so you can post all three and keep the one that holds viewers best. On the command line: `autoedit --opening`, `--hook-text` and `--no-hook`.

Improved:
- Words that are on screen when a video starts are whole on its first frame instead of fading in, since that frame is the one a viewer (and a thumbnail) sees first. Choose an arrival for the text in the Inspector to animate it anyway.

## 0.6.1

Fixed:
- A crash while editing texts, cards and other settings on Windows. Saving the brand settings could crash the program when another program (an antivirus scan, a cloud sync folder) held the file for a moment. Every save now waits and tries again, and a save that still fails shows a message instead of closing the program.
- Changing a setting that makes the edit again (such as the length) no longer throws away the texts, cards and sounds you made or changed. Anything you add or change is kept, moved inside the new length if needed. A new "Keep when the edit is made again" box on each text lets you hand one back to the automatic edit.

Improved:
- If something unexpected goes wrong while you edit, the program saves your work and keeps running instead of closing.
- If the program ever does close unexpectedly, it says so the next time it opens and shows the log file to send us. On Windows a crash report (crash-*.dmp) is saved next to it.

## 0.6.0

New:
- Eight more transitions: zoom through, color flash (in your brand's accent color), dip to white, strobe, shutter, blinds, drop in and impact. There are now 20, each with its own sound.
- Settings for the automatic transitions, in the Trailer panel and the full editor's Auto Edit tab: how many (none, a few, some or lots), the style (mixed, punchy, smooth, glitchy, or chosen by hand from a list of every transition), how fast they play, whether each gets a whoosh or an impact, and a big one where the montage starts. A change makes the edit again by itself, and the settings are saved with the project.
- The Inspector lists every transition with a description of each, and a shot's transition length can be set by hand.

Improved:
- The automatic edit uses every transition of its style before it repeats one, and never puts the same one twice in a row.
- Character spotlights use the new transitions too.

## 0.5.1

Fixed:
- The preview's sound no longer skips or crackles. It is now mixed on a thread of its own, 0.3 s ahead of the speakers, so a slow moment in the interface (opening the next capture at a cut, an export running) can no longer leave a gap. Loud music no longer clips in the preview either: a gentle limiter keeps it clean.
- Exports run at low priority, so the editor stays smooth while they render.
- A mono song or sound plays at its full level instead of 3 dB quieter.
- FFmpeg's remarks about the files it reads (such as "UDTA parsing failed") no longer appear under an export; they are still in the export's log file.

## 0.5.0

New:
- Mark footage: parts the automatic edit must never use, must use, or may use again. Skipped footage is shown, so you can bring it back.
- A content notice or rating card can open a trailer.
- Text can arrive letter by letter.
- Logos and pictures can be videos with transparency (WebM, MOV, GIF).
- A text or picture can have its own place in each output shape.
- A project can keep its own brand values (another game's title, colors) over the shared brand.
- Several cuts of one project, each with its own music start.
- The music's waveform and beats on the timeline.
- Areas that are not action can be drawn over the footage.
- Tracked framing: a steady followed path, and places set by hand.
- A second shape can be previewed side by side (for example 9:16 beside 16:9).
- A long song: the edit uses a passage that ends where a section ends.
- Changing the HUD areas re-scores footage without watching it again.
- Free disk space is checked before writing a movie; every run keeps a log file.

Saving and state:
- Starting a new project or opening another one asks before throwing away changes.
- File > Open recent; the editor reopens the project you worked on last.
- A project never saved is backed up and offered back after a crash.
- The shared brand profile lives in your preferences folder, so a new version or a read-only install keeps it.
- File windows open in a sensible folder; a project you have not named takes the file's name.

Fixes:
- A moved or deleted capture no longer blanks the preview: its shots show as red stripes, export names the missing file, and putting it back brings it back.
- The clock reads minutes, seconds and hundredths.
- Layout fixes at larger text sizes and in narrow panels (timeline buttons, export folder button, long file names).
- Dropped audio with less common extensions (.aiff, .wma, .caf) becomes the music.
