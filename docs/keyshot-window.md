# Size of KeyShot's windows

Seen with KeyShot 2025.1 (Qt 6.6.2) under MetalSharp Wine 17.0 on a Retina screen. The causes were found in a small test window on the same Qt libraries. The faults and the fixes were then checked in KeyShot itself, with size changes and corner drags sent from inside the program.

## Picture cut off at the top, or an empty band above the menu bar

Wine keeps a size for the program's window and macOS keeps one for the Mac window. They could stay different:

- When macOS changes the size (Rectangle or another window manager, the zoom button, a drag) and the program picks another size in response, Wine does not pass that on (`macdrv_WindowPosChanged` skips it while it handles an event from macOS).
- When the program wants a window taller than the screen, for example for a portrait picture, macOS keeps the Mac window on the screen and the program's window stays taller.
- Wine's OpenGL (`winemetalgl.so`) takes any difference in height for a title bar and moves the drawing by that much. With a taller program the menu bar is cut off; with a taller Mac window there is an empty band above it. It does not correct this when only the Mac window changes.

| Test, heights in points | Mac window | Program | Top of the drawing |
|---|---|---|---|
| Program wants 1000, before | 866 | 1000 | 134 above the window |
| Same, now | 866 | 866 | 0 |
| Program picks 680 in a full window, before | 865 | 680 | 185 too low |
| Same, now | 680 | 680 | 0 |

In KeyShot, 27 steps (portrait and landscape, full, half and restored window, several changes in a row, zoom button, corner drags, full screen, GPU mode): with the fix the sizes are equal and the menu bar and the toolbars are complete in all of them. Without it, 8 of the first 20 stay wrong, with the picture 116 to 451 points too high; full screen and GPU mode were not in that list.

Fix, for KeyShot only:

- `keyshot-fonts/dwrite.c`: 0.12 s after the last change Wine compares the two sizes again and sets the Mac window to the program's size. The program decides, as in Windows, but a window with a title bar never gets larger than the screen, nor does its minimum. During a drag every step is held to the program's minimum of that moment. When the program makes the window taller itself, for example for a portrait picture, and its bottom would end up below the screen or behind the Dock, the window moves up. When KeyShot asks for a size that is too large and nothing changes, the window is made 1 point lower and higher again, because Qt would otherwise go on with the size it asked for and the bottom toolbar would be missing.
- `app/dock-name.c`: the drawing moves along when only the Mac window changes. Wine keeps the usable height of the screen, also for the next program, and does not notice that the Dock is back after full screen; it is made to look again when KeyShot opens, after full screen and when the Dock or the screen changes. This part does not work with `SE_DOCK_NAME=0`, or when KeyShot is started without `start.sh` or the app.

Limits: the two can differ for a moment while KeyShot is busy, so the picture can still jump briefly during a drag. After a portrait picture in full screen, KeyShot keeps its larger minimum height for a while, also in landscape; this is the same without the fix.

Off: `SE_KS_WINDOW=0`. Test: `./keyshot-fonts/build.sh && ./keyshot-fonts/tests/run-window-test.sh` (the part in `dwrite.c`).

## Log of the sizes

`SE_KS_SIZELOG=/full/path/sizes.log ./start.sh` writes every change of both sizes: `WIN` lines in pixels for the program, `MAC` lines in points (half as many) for the Mac window, with the position of each drawing in brackets. Off by default. The first size in brackets of the last `MAC` line has to be half of `client` in the last `WIN` line.

## White beside the window during a drag, light line along menus

- Until the program has drawn the new part of a window, macOS shows the background, which is white.
- Wine makes the picture of a window larger than the window (rounded up to 128 pixels) and fills it with the Mac's window colour, also white. This is the band next to the old picture.
- A Mac window is a whole number of points, so on a Retina screen a menu with an odd number of pixels gets one extra row or column. It shows the same fill colour: the light line. Making the window even does not help, because Qt still draws the odd size.
- Fix, in `app/dock-name.c`: with KeyShot's dark theme (`colortheme` in `KSSettings.xml`) both colours become dark grey. The title bar keeps its own colour. With the light theme nothing changes. The theme is read when KeyShot starts.
- The new part is still empty until KeyShot has drawn it; it is only no longer white.
- Off: `SE_KS_BACKGROUND=0`. It is also off with `SE_DOCK_NAME=0`, and when KeyShot is started without `start.sh` or the app, because the library is not loaded then.
- There is no automatic test for this part.

## Highlight in menus

A partly drawn highlight could not be reproduced: with rows on fractional pixels, over an OpenGL view that keeps drawing, every highlight was complete. With the program blocked for 300 ms at a time, the highlight stayed on the old row for a moment and then moved to the right one. That fits KeyShot being busy rendering. Nothing was changed for it.
