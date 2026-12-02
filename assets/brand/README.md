# Brand assets

Put the studio's logo files here. The default brand profile
(`config/brand_config.json`) looks for:

| File | Used for |
| --- | --- |
| `studio_logo.png` | Squashed Bug Games logo: intro sting and end card |
| `game_logo.png` | Titans: Blood Rage title logo: end card and logo slams |

Requirements, so the logos stay sharp in 4K masters:

- PNG with a transparent background (straight, not premultiplied, alpha).
- At least 2160 px on the longer side; larger is fine.
- sRGB colour.

Until these files exist the studio draws the title in the brand's display
font instead, and `tbr_studio --doctor` lists each missing logo as a warning.
