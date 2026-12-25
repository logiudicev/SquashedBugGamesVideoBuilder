# Changelog

## 0.11.0

New:
- **Every thumbnail can be changed.** Click one in View > Thumbnails..., then drag its circles, arrow, words or the picture itself. Scroll over a part to resize it.
- Each picture also has its own words, zoom, brightness and color, and a strip of other moments to choose from. "Back to automatic" undoes the lot.
- Changes are saved by themselves, and are still there to go on with after a restart.
- Arrows go back to earlier sets.

Changed:
- Typing new words redraws the set that is shown.
- The magnifier shows exactly what its small circle is around, and aims higher.

Fixed:
- "Other moments" made the same pictures again when a video had fewer than twelve shots.
- Closing the program after opening the Thumbnails window crashed it on the way out, and preferences changed since were lost.

## 0.10.0

New:
- **Thumbnails for every platform.** Each export also makes a set from the video's best moments: a big hit with large words, a close-up without words, two moments side by side, the whole fight with the title, two clickbait ones (all in good fun) and the box art. Each comes in the size for YouTube, TikTok/Reels/Shorts, Instagram and square.
- **View > Thumbnails...** shows them all, takes your own words, makes another set from other moments, or uses the frame you paused on.
- `tbr_studio thumbnails` does the same from a terminal, and `make` includes a set.

Changed:
- The box art is now one of the set, instead of a file of its own beside each export from the editor.

## 0.9.2

Added:
- "Cards and text" has an Edit button on every text card: when it shows, for how long, where, how big and how it arrives.
- Texts added on the timeline are listed there too.
- Click a text in the preview to change it.

Fixed:
- Adding, changing or removing a text card shows at once, without making the whole edit again.
- In a trailer with a shot changed by hand, changing a text card's words or adding one did nothing to the video. Both now show at once.
- The Brand tab's callouts changed only the profile, never the video being edited. They are now the same list as in "Cards and text".
- A card the automatic edit found no room for says so, with a button to put it in.
- A card in the way of a text of your own moves to the next bar instead of being left out.
- Texts added at the same moment no longer lie on top of each other.
- A text removed while the edit is being made no longer comes back.

## 0.9.1

Fixed:
- In a video longer than all its songs together, a song could come round again as only its silent last two seconds. Songs now come round whole.
- With several songs, one played to its end could leave a hole of a second or two where it had faded away. It is now left before it fades.

## 0.9.0

New:
- **Eleven more transitions:** spin, warp speed, pixelate, shockwave, tape glitch, swirl, seamless slide, light leak, shatter, splatter and TV off. The automatic edit uses them in the styles they suit.
- **Camera moves**, in every shape, widescreen too: push in, pull out, follow the hero up close, snap zoom onto the hit, step zoom, sweep in, tilt and handheld. The automatic edit gives them to some shots, most or none; any shot's own can be set in the Inspector. Handheld is never chosen automatically.
- **Shot effects:** speed lines, glowing edges, shockwave, old tape, comic print, and black and white with one color. A few land on the hardest hits by themselves; any shot can have one.
- **No limit on length.** Tick it and the video runs for as long as there is footage worth showing (or fights, with **Fights only**). A length can also be typed, up to 23 hours; the slider goes to 30 minutes. Videos of more than two and a half minutes build up again and again, instead of crawling and then flickering for minutes.

Changed:
- Square and tall crops of a shot whose camera closes in aim at the height of the action, not the middle of the picture.

## 0.8.8

Fixed:
- The names of the second and later songs could only be replaced, not edited: they were gray hints in empty boxes. They are now real text, as for the first song. Clearing a box brings the automatic name back. The same goes for **Names start with** in the Brand panel.

## 0.8.7

Added:
- Every song gets its credit on screen when it is first heard, not only the first one. The title comes from the file's name and the artist and album from the first song; each can be changed under the first song's credit. A credit moves up when a callout is on screen with it.

Fixed:
- With several songs, each now sets the pace of its own part. Shot lengths went by the first song's tempo and the average of all of them, so a slow song after a fast one was cut too slowly, and the other way around. (The cuts were on each song's own beat already.)

## 0.8.6

New:
- The cutting shifts gear with the drums. A song mixed loud throughout, at one tempo, still goes from half time to double bass drums and back; shots now get longer and shorter with it.
- Songs whose tempo really changes are followed through the change, instead of being held to one tempo from start to end.
- **Callout font**, in the Brand panel: callouts always had the title font. Left empty, they still do. Each font now says what it is used for.
- **Bundled...** and **Strength** (0 to 200 %) for the color grade.

Fixed:
- A color grade that could not be read was left out without a word. The Brand panel now says what is wrong, and many more files can be read: 1D tables, other input ranges, and those with notes from other programs.
- The flash of a hit was followed by three frames under a gray veil. The picture now burns bright and settles, and black stays black.
- Bar lines, and so the cuts, could be a beat off in songs with a steady bass.

## 0.8.5

New:
- Songs change by themselves. With several songs in a trailer, teaser or loop, the video is shared evenly between them, each playing its strongest stretch instead of its beginning, and every change lands on a bar line and a cut. **Change song**, under the list of songs, sets another pace: every 8, 15, 30 or 60 seconds, or when each song ends (as before). On the command line: `autoedit --song-seconds`. An existing project changes when its edit is made again.

Fixed:
- Scrolling over the picture zoomed into it by accident, which looked as if texts were cut off. Zooming now takes Ctrl (Cmd on a Mac) and the wheel, and the label says that exports are not affected.
- The warning that parts of the sound are muted ran off the panel. It now wraps, with **Hear everything again** beneath it.

## 0.8.4

New:
- **Fights only**, in Auto Edit and on the simple screen (`autoedit --fights-only`): leaves out running and standing about. When there is not enough fighting for the length asked for, the video is made shorter instead of being filled up. Parts marked must-use still go in.

## 0.8.3

Improved:
- Far fewer shots of running and standing about. A fight takes two: somebody moving beside the hero now counts most, and all captures are scored on one scale, so the liveliest moment of a dull capture no longer ties with a brawl in another. On the test captures, fighting went from 55 % to about 70 % of a 60 s trailer (nearly all the fighting there is) and from 67 % to 91 % of a teaser.
- Shots are packed closely into the footage, so that fights are not cut into scraps too short to use.

Fixed:
- In 1:1, 4:5 and 9:16, giving a shot another start left the crop on its old path, away from the hero. The path, and the places set by hand, now move with the footage.

## 0.8.2

Fixed:
- In 1:1, 4:5 and 9:16 the crop chased fires burning behind a fight and lost the hero, who ended up at the edge or out of the picture. Flicker that stays at one place in the level no longer counts as somebody moving, and the crop keeps closer to where the camera holds the hero. Captures are looked at again the first time an edit is made; press **Generate again** on an existing project to get the new framing.

## 0.8.1

Fixed:
- After one **Generate again** with a shot changed by hand, later setting changes did nothing and nothing said why. The program now says so every time, and the simple screen shows it for as long as it is true, with **Make it again** and **Let go of my changes**.
- Showing another cut while an edit was being made rebuilt the wrong cut and left the new one empty. The cut list waits until the edit is done, and an edit always goes to the cut it was made for.
- **Make all three openings** carried on into the next project opened, adding two cuts to it.
- **Quit without saving** (and **Don't save**) left the backup behind, so every later start offered the discarded changes again.
- A teaser or loop made on the command line opened in the editor as a 60 s trailer and was remade as one. The kind and length of each cut, and the project's tempo, bar shift, HUD areas and opening cards, are now saved as asked for, and `autoedit` without those options makes a cut again as it is (also after another cut was added).
- Opening the program a second time said the first one had crashed. Each open window now holds a mark of its own, so a second window is never taken for a crash, and a real crash of one is still reported whatever the others did since.
- Opening a project stalled for seconds while the whole song was measured. The measure is now about five times faster (the same level, to the hundredth of a decibel, and no memory to speak of), and a song's level is remembered between runs.
- A shot trimmed to before its blow played its own sound at full level; a shot given a new start kept its blow, freeze and boom at the old frame. They now follow the footage at any speed and through slow motion, a boom you adjusted moves with its freeze, and a freeze trimmed away is gone instead of coming back silent. A blow left just outside a shot is not brought out.
- Making a dev log's held card longer put narration under it.
- A mute you chose is kept when slow motion is switched off (in a dev log this doubled the voice). A shot muted because of its speed or slow motion is heard again when it is back at normal speed, also when that is done later.
- A watermark that reaches to the very end of the video was cut off at the last shot by any trim and every time the edit was made again, and a badge on the end card jumped back onto the last shots. Both now stay where they are. A dev log's progress bar stopped early when a shot was made longer.
- **Starts at** and **Speed** could push a shot past the end of its capture, which froze the picture.
- Pressing just to the right of a cut on the timeline and dragging trimmed the next shot by the previous shot's length. It now trims the shot before the cut.
- In a narrow window the timeline's buttons and the cut list went out of sight; the row now wraps.
- A selected sound effect stayed selected across cuts and projects (also when Undo brought up another cut), so Delete could remove another one.
- **In stereo** offered choices that did nothing for impacts and risers.
- Two exports started one after the other (a master, then a draft) could get the same file name, and the later one replaced the earlier. Each now gets its own version number.
- An export whose voice-over, own sound or picture file was missing finished as **done** without it. It is now refused with the file's name, like missing footage; anything else an export leaves out is shown with the finished job.
- A HUD trimmed off a capture came back as streaks during whip pans and drop-ins. Slides, zooms and motion blur now repeat the edge of the trimmed picture.
- A long song credit ran off the frame in 9:16, 1:1 and 4:5; long QR labels ran into each other on the end card. Both are set smaller to fit.
- The studio card in 9:16 sat on plain black instead of over its blurred copy.
- Small print, a watermark or a logo that starts on the first frame was nearly invisible on it.
- In 9:16, 1:1 and 4:5 the crop that follows the hero kept sliding while an impact frame held the picture still. A crop place set on the frozen picture now belongs to that picture.
- A dev log saved by an earlier version, with a shot in slow motion, doubled the voice when the slow motion was switched off.

Improved:
- A shot kept by hand has an amber top edge on the timeline, and its **Keep this shot** box is at the top of the Inspector.

## 0.8.0

New:
- Sound effects in stereo. A whip pan's whoosh travels the way the picture does, a zoom's opens from the middle outward, a riser opens up as it climbs, and an impact lands in the middle and rings out wide. Bass stays centered and nothing is lost on a phone's one speaker. Select an effect to choose its movement (**In stereo**).
- Four kinds of impact (a boom, a slam, a ring of metal, a crunch) instead of one thud, with a body and a crack that small speakers can play. Whooshes have body under the hiss, and risers are heard from early on and stop a breath before the hit.
- Your game's blows are heard. Each shot's own sound opens up around its blow and stays low the rest of the time, so the hits come through without the game's own music fighting the song. **Game sound: bring out the hits only** in the Inspector turns this off.
- A voice-over's **How far** slider sets how much the music drops under it; a new sound starts at 12 dB.

Fixed:
- The drop is no longer turned down. The music dropped 6 dB under every effect and took over a second to come back, so the biggest moment was quieter than the build-up. Now it steps aside by 3 dB for hits only and is back in a fifth of a second.
- The drop lands on the beat the music kicks in on. It could be up to a bar late when the break before it was not a whole number of bars. One set by hand snaps to the nearest beat.
- Every song plays at one level, so a loud master no longer buries the hits and a quiet mix no longer makes them boom.
- Trimming, removing or moving a shot takes its sounds, texts and chapters with it. Before, every later whoosh, impact and callout was left behind, and a dev log's voice went out of sync with the picture.
- Changing a transition or a freeze by hand changes its sound too, and a freeze added by hand has one.
- One Ctrl+Z takes back one thing. Dragging two different shots, or retyping two texts, used to be undone together.
- Shots you change by hand are kept. Changing a setting no longer remakes the edit over them; the program says so and waits for **Generate again**.
- A project could be saved that would not open again (a typed value outside a slider's range). Such values are now refused, and files already saved that way open.
- Importing subtitles that are not UTF-8 crashed the program at the next automatic backup. They are now read (Windows-1252), and no text can stop a save.
- With too little footage, the edit lost whole sections and slipped against the music. It is now planned shorter from the start, and says how long it could be.
- A song shorter than the video stopped dead under the end card. It now loops on a bar line.
- With several cuts, a new song left the other cuts silent, and a song could not be removed. Each cut also keeps its own opening and song join through a save.
- **Find missing files** now re-points voice-overs, pictures, own sounds and the character portrait too, not only footage and music.
- A dev log could cut away to footage marked "never use" or to a menu.
- Must-use marks no longer cancel the hook or make the three openings the same.
- Callouts are no longer dropped from teasers that show the song credit.
- Loops and short shots at slower tempos get their impact frame, and a freeze no longer lands right after another boom.
- A loop with its end card off no longer fades its music, so it can repeat without a hole.
- A sound file that changes from stereo to mono part way crashed the program; one damaged frame no longer rejects a whole file; an MKV or WebM whose sound starts late is read at its full length.
- Your own risers are lined up by their climax, not the end of their tail, and several recordings of one kind take turns.
- Moving a slider while the preview plays no longer builds every effect again (the sound could stutter).
- A shot at any speed but 1x mutes its own sound, which cannot follow the picture; switching slow motion off gives the sound back.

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
