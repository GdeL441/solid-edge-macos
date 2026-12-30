# Letters in KeyShot

Two separate faults: uneven spacing, and the wrong font in some languages.

## Uneven letter spacing

KeyShot's menus and toolbar showed gaps and collisions inside words: "Rend er", "Works paces", "Ed it".

### Cause

- KeyShot (Qt 6.6.2) lays out its interface at a small size and enlarges it with `SE_KEYSHOT_SCALE` (2.5). For each letter it asks DirectWrite for a 9 px letter and a transform of 2.5x.
- Wine's `dwrite` loads the outline at 9 px first. The Segoe UI file in the prefix (Selawik) has no hinting instructions, so FreeType's automatic hinter moves the stems to whole pixels of that 9 px grid. Wine then enlarges the result, and the shift of up to half a pixel grows to more than a pixel.
- The spacing between the letters was right: Qt uses the unrounded widths. Only the letters inside their space were off, by up to 1.5 px.

`SE_KEYSHOT_SCALE`, `FREETYPE_PROPERTIES` and Qt's other font engines do not help: Qt's FreeType engine rounds the widths instead, and its default engine uses the same DirectWrite call.

### Fix

`keyshot-fonts/dwrite.c` builds a small `dwrite.dll` that sits next to `keyshot.exe`. It passes everything to Wine's `dwrite.dll`, except for a single enlarged letter: that is requested at 512 px with a transform that shrinks it to the same final size, so the hinter's shift is no longer visible.

`apply-config.sh` copies it and sets `dwrite=native,builtin` for `keyshot.exe` only. Solid Edge does not use it, and its fonts are unchanged.

To go back: delete `dwrite.dll` from both `KeyShot Studio/bin` in the prefix and `keyshot-fonts/out`. That also takes away the font name and the window fix ([keyshot-window.md](keyshot-window.md)).

### Test of the spacing

`./keyshot-fonts/build.sh && ./keyshot-fonts/tests/run-text-test.sh` makes the same DirectWrite calls as Qt and measures each letter's left edge against its outline. Largest shift under MetalSharp Wine 17.0: 1.47 px without the fix, 0.45 px with it.

## Wrong font outside US English

With `LANG` set to `en_GB`, `nl_BE` or `fr_BE` (iTerm passes it on), KeyShot's interface was drawn in Tahoma. The installed app starts without `LANG`, so it ran as US English and showed Selawik, which looks clearer.

### Cause

- The registry (`HKCU\Control Panel\Desktop\WindowMetrics`) says `Selawik`. In these languages Wine's `SystemParametersInfo(SPI_GETNONCLIENTMETRICS)` answers `Selawik Light`.
- Qt looks for a font family of that name through DirectWrite, finds none, and falls back to Tahoma.

Changing the language in `env.sh` would also change the date and number formats of Solid Edge, so the fix is in KeyShot's `dwrite.dll`: when the answer is the registry's name with something added, Qt gets the name from the registry. It does this by redirecting the calls of `Qt6Gui.dll`, `Qt6Widgets.dll` and `qwindows.dll`. It works however KeyShot is started.

Off: `SE_KS_FONTNAME=0`. Test: `./keyshot-fonts/tests/run-window-test.sh` (en_GB, nl_BE, fr_BE, en_US).

## Not done: letters at their final size

Asking for each letter at 22.5 px instead of shrinking it from 512 px gives sharper edges but less even spacing. Measured with Selawik, 9 px at 2.5x:

| | Edge contrast (higher = sharper) | Sideways shift, standard deviation |
|---|---|---|
| Wine alone | 0.60 | 0.89 px |
| Current fix | 0.62 | 0.31 px |
| Final size | 0.77 | 0.42 px |

For comparison, Tahoma with the current fix: 0.58 and 0.40 px. Wine ignores the part of a pixel by which Qt offsets a letter.
