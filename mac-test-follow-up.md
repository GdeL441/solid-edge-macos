# Solid Edge on macOS: follow-up to the Mac test report (22 Dec 2026)

For the agent or person working on the Mac. Based on commit `4bf881a` ("for claude").
Fixes are in `mac-test-fixes.patch`, next to this file.

**What has been tested:** everything below was built and tested on Linux with Wine 9 and Mesa. Nothing has run on a Mac, with WineMetalGL, or with Solid Edge itself yet.

## Do this on the Mac

1. Close Solid Edge. In the repo, on commit `4bf881a`:
   ```bash
   git switch -c mac-test-fixes
   git apply --check /path/to/mac-test-fixes.patch && git apply /path/to/mac-test-fixes.patch
   ./opengl-wrapper/build.sh
   ./opengl-wrapper/tests/run-memdc-test.sh     # expect the same single failure as before (Arial 'W')
   ./opengl-wrapper/tests/run-memdc-speed.sh    # keep these 4 lines
   ./start.sh                                   # also installs the new DLL
   ```
2. Corner resize: make the main window **not** maximized, then drag its bottom-right corner. (A maximized window cannot be resized by its corner on Windows either.)
3. Open two 3D models and switch between them about ten times. Then switch between a model and a drawing.
4. Place a few dimensions in Draft, and a Smart Dimension in a 3D sketch.
5. For the first-use hang, start after a reboot with:
   ```bash
   MEMDC_GL_HANGLOG=500 ./start.sh
   ```
   Pick a tool, wait until the hang is over, open the Smart Dimension box once, and quit.

**Send back:** the 4 speed lines, yes/no for steps 2 to 4, and the `UI thread busy` blocks from `logs/start.log`.

If something got worse, turn off one fix at a time in front of `./start.sh`:

| Symptom | Switch |
|---|---|
| A document stays blank or appears late after switching | `MEMDC_GL_HIDE_COVERED=0` |
| Wrong or missing pixels in Draft, or "wrong pixels" in the speed test | `MEMDC_GL_TEX_SEED=0`, then `MEMDC_GL_PBO_READ=0` |
| Resizing behaves oddly | `MEMDC_GL_SIZEGRIP_FIX=0` |

## Results per issue

| # | Issue | Status |
|---|---|---|
| 6 | Bottom-right corner resize | Cause found, fixed, reproduced before and after |
| 5 | Flicker, other models show through | Two causes found and fixed; needs a look on the Mac |
| 1 | Slow dimensions in Draft | Likely cause found, fixed; speed gain not measured yet |
| 3 | Slow Smart Dimension and value box | The drawing part probably shares the cause of 1; the slow box is still open |
| 2 | 5 to 10 s hang on first tool | Suspected cause ruled out; real cause unknown, recorder added |
| 4 | Empty KeyShot icon | Not investigated; compare with Windows first |

### 6. Bottom-right corner

The first suspect, `MEMDC_GL_MAXFRAME_FIX`, is not the cause: that code only acts when the window is maximized, apart from filling in the maximum size.

The corner belongs to Solid Edge's status bar (Codejock `CXTPStatusBar`), which answers "bottom-right corner" to the hit test. Wine then sends the resize command `0xF008` to the status bar itself. The status bar passes on only `0xF006`, so the main window never hears about it. This was read from Solid Edge's own `ToolkitPro` DLL and from the Wine source.

**Fix:** `size_grip_frame()` in `memdc_gl.c` sends that mouse click to the main window. In a test window built the same way, the drag changed nothing before (600x400 stayed 600x400) and works after (700x460).

### 5. Other models show through

1. **Old model stays on top for 250 ms.** The wrapper hides a covered document by placing cover windows on it. WineMetalGL deliberately waits 250 ms before it honours a new cover (`HOLE_DELAY_MS` in its `unix_window.m`). It hides a window that is *not visible* without that wait. The wrapper now reports a fully covered document as not visible. In the test, using WineMetalGL's own placement code, the old document is reported hidden within about 10 ms of the switch.
2. **Half-drawn or outdated picture gets shown.** "Something was drawn to the front" was one value for all documents. It is now kept per OpenGL context, which also answers points 1 to 4 under issue 5 in the report. The new test had 6 of 10 front-buffer checks failing before and none after.

Part of this came from the previous patch (`repo-fixes.patch`): it also marked the screen as changed while drawing into a bitmap or while recording a display list. That is corrected.

### 1 and 3. Slow dimensions

Draft draws into a bitmap of about 2966x1337 (16 MB) and copies it to the graphics card and back on every update. According to the WineMetalGL 4.9.1 source:

- `glDrawPixels` checksums all 16 MB one byte at a time (17 ms on the test server) and keeps up to 512 old images, which could grow to gigabytes.
- `glReadPixels` into normal memory makes two extra copies and swaps colours on the CPU.

The previous patch also doubled the cost of the wrapper's own checksum (1.1 to 2.4 ms per pass on the test server).

**Fix:** upload through one reused texture, read back through a pixel buffer, and a checksum that is back to 1.1 ms and still catches every single-pixel change. Every pixel matched in the tests. If a transfer fails, the wrapper falls back to the old way by itself.

**Not proven:** on Linux the new transfers are *not* faster (about 14 ms against 11 ms per update), because Mesa does not have WineMetalGL's slow paths. `run-memdc-speed.sh` shows whether they help on the Mac. If a line with the old transfers is faster, tell us and the default will change.

### 2. Hang on the first tool

"Failed to set Metal cache path" is harmless. It comes from Mullion's `dxgi.dll`, which builds its own path and reads none of the three variables in `env.sh`. Only `MULLION_SHADER_CACHE_PATH` is read (by `d3d11.dll`), and its value is fine. `MTL_SHADER_CACHE_PATH` and `DXMT_METAL_CACHE_PATH` do nothing in Mullion. The README line about this is corrected.

`MEMDC_GL_HANGLOG=500` writes where the program is while it hangs. One quick comparison worth doing: start once with `SE_ENHANCED_TOOLTIPS=0 ./start.sh` (the next normal start turns them back on), because the tooltips load a complete browser engine.

### 4. KeyShot icon

First look at the same button in Assembly in Solid Edge on Windows. If it is empty there too, there is nothing to fix.

## Do not spend tokens on

- Changing the Metal cache path or its variables.
- `MEMDC_GL_MAXFRAME_FIX` for the corner resize.
- Reading all of `memdc_gl.c` for the hang. Get the hang log first.

## Small things noticed

- `0008-…patch` and `repo-fixes.patch` in the repo root are already applied and can be deleted.
- The installer's backups of the app (`*.backup-<date>.app`) pile up, and each is several GB.
- The error message in `start.sh` only appears for failures before Solid Edge starts, because `exec` replaces the script.
