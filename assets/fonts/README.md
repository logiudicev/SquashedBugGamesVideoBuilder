# Bundled fonts

Every font here is licensed under the SIL Open Font License 1.1, which allows
commercial use, including in trailers and advertising, and redistribution with
this repository. Each folder carries the font's own `OFL.txt`.

| Folder | Files | Role | Source |
| --- | --- | --- | --- |
| `Anton` | `Anton-Regular.ttf` | Heavy display: title slams, calls to action | github.com/google/fonts `ofl/anton` |
| `BebasNeue` | `BebasNeue-Regular.ttf` | Condensed display capitals | github.com/google/fonts `ofl/bebasneue` |
| `Cinzel` | `Cinzel-Variable.ttf` (weight 400 to 900) | Classical, engraved titles | github.com/google/fonts `ofl/cinzel` |
| `Oswald` | `Oswald-Variable.ttf` (weight 200 to 700) | Condensed callouts | github.com/google/fonts `ofl/oswald` |
| `Montserrat` | Medium, SemiBold, Bold, ExtraBold, Black | Callouts, subtitles, small print | github.com/JulietaUla/Montserrat `fonts/ttf` |
| `Inter` | `Inter-Variable.ttf` | The studio's own interface | github.com/google/fonts `ofl/inter` |

The OFL forbids selling the font files on their own and reserves some font
names for unmodified versions. Do not edit and re-save these files under the
same name.

To use a different font, add its `.ttf` or `.otf` here (with its licence) and
point `fonts.display` or `fonts.body` in `config/brand_config.json` at it.
`tbr_studio --doctor` confirms that each font loads and shapes text.
