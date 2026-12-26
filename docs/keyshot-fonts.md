# Uneven letter spacing in KeyShot

KeyShot's menus and toolbar showed gaps and collisions inside words: "Rend er", "Works paces", "Ed it".

## Cause

- KeyShot (Qt 6.6.2) lays out its interface at a small size and enlarges it with `SE_KEYSHOT_SCALE` (2.5). For each letter it asks DirectWrite for a 9 px letter and a transform of 2.5x.
- Wine's `dwrite` loads the outline at 9 px first. The Segoe UI file in the prefix (Selawik) has no hinting instructions, so FreeType's automatic hinter moves the stems to whole pixels of that 9 px grid. Wine then enlarges the result, and the shift of up to half a pixel grows to more than a pixel.
- The spacing between the letters was right: Qt uses the unrounded widths. Only the letters inside their space were off, by up to 1.5 px.

`SE_KEYSHOT_SCALE`, `FREETYPE_PROPERTIES` and Qt's other font engines do not help: Qt's FreeType engine rounds the widths instead, and its default engine uses the same DirectWrite call.

## Fix

`keyshot-fonts/dwrite.c` builds a small `dwrite.dll` that sits next to `keyshot.exe`. It passes everything to Wine's `dwrite.dll`, except for a single enlarged letter: that is requested at 512 px with a transform that shrinks it to the same final size, so the hinter's shift is no longer visible.

`apply-config.sh` copies it and sets `dwrite=native,builtin` for `keyshot.exe` only. Solid Edge does not use it, and its fonts are unchanged.

To go back: delete `dwrite.dll` from both `KeyShot Studio/bin` in the prefix and `keyshot-fonts/out`.

## Test

`./keyshot-fonts/build.sh && ./keyshot-fonts/tests/run-text-test.sh` makes the same DirectWrite calls as Qt and measures each letter's left edge against its outline. Largest shift under MetalSharp Wine 17.0: 1.47 px without the fix, 0.45 px with it.
