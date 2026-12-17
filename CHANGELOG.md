# Changelog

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
