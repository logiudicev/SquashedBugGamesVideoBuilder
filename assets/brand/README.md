# Brand assets

Put the studio's logo files here. The default brand profile
(`config/brand_config.json`) looks for:

| File | Used for |
| --- | --- |
| `studio_logo.png` | Squashed Bug Games logo: intro sting and end card |
| `game_logo.png` | Titans: Blood Rage title logo: end card and logo slams |

What is here now:

- `studio_logo.png`: the Squashed Bug Games logo, a full picture without
  transparency. It is used as the full-screen studio card that opens a trailer.
- `game_logo.png`: the Titans: Blood Rage title screen and box art, trimmed of its
  white side bars. It is the hero picture of the end card.

A logo **with** a transparent background is treated as a mark: it can sit small in a
corner or at the foot of the end card. A picture **without** transparency is treated
as a full card and is never shrunk into a corner.

A logo can also move: a WebM (VP8 or VP9 with alpha), a QuickTime movie (ProRes 4444,
Animation or PNG), an animated GIF or an APNG. Point the brand profile (or the Brand tab)
at it. It plays once when a card opens and stays on its last frame; small logos loop.

To replace either, save the new file under the same name. Larger is better: at least
2160 px on the longer side keeps it sharp in 4K. Use sRGB color and, for marks,
straight (not premultiplied) alpha.
