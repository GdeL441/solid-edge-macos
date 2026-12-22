# Solid Edge on macOS: review and work instructions for agents

Repo: https://github.com/GdeL441/solid-edge-macos, reviewed at commit `beeca0d` (22 December 2026). Line numbers refer to that commit.

## How to read this

Every finding has an evidence label:

- **REPRODUCED**: the faulty behaviour was triggered by running the repo's own code on Linux (Wine 9, Mesa software OpenGL). That proves the logic error. It does not prove that Solid Edge hits it on a Mac.
- **CODE**: found by reading only. Confirm it before changing much.
- **MAC**: can only be settled with Solid Edge running on the Mac.

- **SE FILES**: checked against the program files of a Windows installation of Solid Edge 2026 (`Edge.exe` 226.00.01.004). The files were only read, not run.

Nothing in this review ran on a Mac or with Solid Edge itself. Links from a bug to something a user sees are likely explanations, not confirmed causes.

## Start here: 5 minute test on the Mac

Three of the drawing bugs sit in speed optimisations that can be switched off without rebuilding. Close Solid Edge, then add these lines to the end of the `config.conf` that is in use:

```bash
export MEMDC_GL_LAZY_MEMDC=0        # finding 1
export MEMDC_GL_READPIX_CACHE=0     # finding 4
export D2D1_WIC_POOL=0              # finding 7
```

- Dev checkout (`./start.sh`): `config.conf` in the repo.
- Installed app: `~/Library/Application Support/SolidEdge2026/config.conf`.
- Portable app: `Solid Edge 2026.app/Contents/Resources/content/config.conf`.

Also check `SE_PERF_PROFILE`. If it is `balanced` or `fast`, set it to `quality` (finding 5).

Start Solid Edge and repeat whatever looks wrong. If it is fixed, remove the lines one at a time to find the responsible one. Expect it to be slower with all three set. This is a diagnosis, not the final fix. Do not set `D2D1_WIC_SVG_FASTPATH=0` without `D2D1_WIC_POOL=0`: on its own it makes finding 7 worse.

## Rules for changing this repo

1. Keep the existing compatibility fixes (`MEMDC_GL_HUD_VIEW=fix`, `MEMDC_GL_OLEMENU=fix`, exit guard, buffer regions, font outlines). `docs/` explains why each exists.
2. Keep full Retina as the default (`SE_RETINA_UI=1`, `SE_RETINA_VIEWPORT=1`, `SE_DPI=192`). Lowering it is not a fix.
3. `env.sh` and `app/launcher.sh` duplicate the configuration logic. Change both.
4. When `apply-config.sh` must write different registry values, bump the version in `STATE` (line 31), or existing installs skip the change. DLLs are compared by content and need no bump.
5. Keep the `d2d1.dll` ordinals. Solid Edge imports `D2D1CreateFactory` by ordinal 1.
6. Ask the user to save and close Solid Edge before replacing DLLs or running a script that calls `wineserver -k`.
7. Do not commit or upload Siemens files, the installer ZIP or licence data.
8. One finding per commit. Do not rewrite `memdc_gl.c`.

## Ready-made patches

In `patches/` next to this document. They have not been applied to the repo.

| File | Fixes | Status |
|---|---|---|
| `repo-fixes.patch` | 1, 2, 3, 4 (partly), 9 | Applies to `beeca0d`. Repro tests pass after it. The repo's `memdc_test` gives the same result before and after: 89 checks pass and 5 fail, the 5 from the Linux setup. |
| `0008-d2d1-wic-deferred-state-and-pool-clear.patch` | 6, 7 | Applies after patch 0007. Repro tests pass after it. |

To use them:

```bash
git apply path/to/repo-fixes.patch
cp path/to/0008-*.patch d2d1-build/patches/
# add 0008 to the patch chain in d2d1-build/build.sh, after 0007
./opengl-wrapper/build.sh
./opengl-wrapper/tests/run-memdc-test.sh
./d2d1-build/build.sh
./start.sh          # apply-config.sh copies the new DLLs into the prefix
```

For the Mac app instead of the dev checkout, back up first (finding 12), then run `./setup.sh --rebuild`.

Remove the `export` lines from the 5 minute test first, otherwise the patched code is not exercised.

---

# What the real Solid Edge files show

18 program files from a Windows install were read. The version is the one the repo's docs name (226.00.01.04), so this should also hold for the Mac. Compare file versions first if an update has been installed.

**The binary patches match.** All of these fit this version:

- both `view.dvx` lock checks and the view cube table entry
- the Codejock icon atlas patch in `ToolkitPro2410vc170x64U.dll`, including its cross-checks
- the radial menu exports in `control.dll`
- the `OleSetMenuDescriptor` import in `jengine.dll`, used by the Close Sketch fix
- `JGetBufferRegionLevel` at `Visual.dll+0x44c680`

So a mismatch with these files is not the cause of a broken button on this version. The Wine-side patches (`ntdll`) were not checked.

**What it changes in the findings:**

| Finding | Result |
|---|---|
| 7, old icon shows through | **More important.** Solid Edge's own icon code uses exactly the pattern that fails. |
| 6, icon loses its position | **Less important.** That icon code never changes position, scale or clip between draws. |
| 2, front buffer not shown | **Narrower.** The main 3D path copies back to front with `glCopyPixels`, which already works. At least one other path in `Visual.dll` selects the front buffer and calls `glClear` (`+0x49e216`), which is affected. |
| 4, unknown draw calls | **Low.** `Visual.dll` can load `glMultiDraw*`, instanced draws and `glClearBuffer*`, but no direct call was found in `Visual.dll` or `render.dll`. An indirect call could have been missed. |
| 1, 3, 5 | No change. These files neither confirm nor rule them out. |

---

# Findings: drawing and UI

### 1. Thin lines disappear in 2D views (REPRODUCED, highest priority)

`opengl-wrapper/memdc_gl.c:3064`, `hash_memdc_strip`

To skip uploads, the wrapper hashes the bitmap, but the loop steps `i += 2` and so looks at only two of every four pixels. A thin vertical line that Windows drawing code puts in the other two columns is not noticed. The next OpenGL pass then copies its own picture back and **erases the line**.

Test: a 1 px vertical line between two OpenGL passes. At x mod 4 = 0 or 1, 64 of 64 pixels survived. At 2 or 3, 0 of 64 survived. With `MEMDC_GL_LAZY_MEMDC=0` all survive.

Likely symptoms: missing or flickering vertical lines, dimension lines, cursors or text strokes in Draft and sketches, depending on horizontal position.

Fix: hash every pixel, including the last one at odd widths. In the patch. Then run `./bench/run.sh` to check the cost.

### 2. Drawing to the front buffer is not always shown (REPRODUCED, SE FILES)

`memdc_gl.c`: `glCallList`, `glDrawArrays`, `glDrawElements`, `glRect*`, `glBitmap`, `glClear`; `bufregion.c:262`

The wrapper presents front-buffer drawing at `glFlush` only when `front_dirty` is set, and only `glBegin`, `glCopyPixels`, `glDrawPixels` and `glBlitFramebuffer` set it. The calls above and a buffer-region restore gave 0 presents, against 1 for `glBegin`.

Related, `wglMakeCurrent` (line 5914): `current_draw_buffer` is one global, although the draw buffer belongs to each OpenGL context. After leaving context 1 on the front buffer, context 2 got an unwanted present while drawing to its back buffer.

Likely symptoms: hover highlights that appear late or stay behind, and flicker with several views open.

Fix: in the patch. **MAC**: verify highlights, selection rectangle and view cube, and watch for new flicker because there will be more presents.

### 3. Buffer regions save or restore the wrong thing (REPRODUCED)

`opengl-wrapper/bufregion.c`

- Line 262: a restore into a memory bitmap sets `gl_dirty` but not `dirty_full`. If a clipped draw follows, only the clipped part is copied and the restored background is lost.
- Line 244: `default_buffer()` asks for `GL_DOUBLEBUFFER` after `region_storage()` (line 232) has bound another framebuffer. On Mesa, the first save after opening or enlarging a view then read the front buffer instead of the back buffer. WineMetalGL may answer differently (**MAC**).

Fix: in the patch.

### 4. Stale image from the glReadPixels cache (REPRODUCED, SE FILES)

A buffer-region restore did not invalidate the cache, so a cached read returned the old picture. The patch fixes that.

Still open: draw calls obtained through `wglGetProcAddress` that the wrapper does not know, such as `glMultiDrawArrays`, `glDrawArraysInstanced` and `glClearBuffer*`. `glMultiDrawArrays` was reproduced. Do this last: no call to them was found in the Solid Edge files. If needed, wrap them like `my_DrawRangeElements`. A `wglGetProcAddress` log only shows that a function was loaded, not that it is used. The same functions also need `memdc_mark_dirty`.

### 5. The `balanced` and `fast` profiles break the 3D view (REPRODUCED)

`memdc_gl.c:2542` (`setup_backend_hooks`), `env.sh:39`, `app/launcher.sh:431`

These profiles set `SE_RETINA_VIEWPORT=0`. The wrapper then halves every viewport, but the matching half, shrinking the drawing surface, only hooks Mesa's `libgallium_wgl.dll`, which this project no longer uses. In the test, a full-window shape did not reach the top-right test point: only the lower-left quarter should be filled. The performance log has a 1x viewport measurement only for the old Mesa backend.

Fix: either remove `SE_RETINA_VIEWPORT=0` from both profiles and the README, or make the wrapper ignore it when `is_wmgl` is true and print one warning. Preferred: do both now, and reintroduce 1x rendering only through a WineMetalGL setting if it has one. Then remove the dead Mesa hooks.

Accept when all three profiles fill the whole 3D window.

### 6. Icons with an overlay lose their base image (REPRODUCED, low priority)

`d2d1-build/patches/0004` and `0007`, `d2d_wic_flush_cpu_state`

The first SVG icon is held back and drawn later, but with the position, scale and clip of the **next** drawing call. A 32 px red icon followed by a small green badge gave only the badge. With `D2D1_WIC_SVG_FASTPATH=0` both appear.

The icon code in `control.dll`, `Visual.dll` and `corevw.dvx` does not do this, so it probably does not explain bad icons. Other files that draw through Direct2D were not checked.

Fix: patch 0008 restores the original state and flushes before the constant buffers are written.

### 7. The previous icon shows through the next one (REPRODUCED, SE FILES, high priority)

`d2d1-build/patches/0006`, `d2d_wic_pool_acquire`

Icon surfaces are reused but not cleared. Windows gives an empty surface each time, and Solid Edge relies on that: its icon code in `control.dll` (`+0xde1c0`), `Visual.dll` (`+0x152500`) and `corevw.dvx` (`+0x34ef0`) never calls `Clear`. It draws the icon once, or three times when an option bit is set.

The same call order was replayed with two half-transparent icons, one on the left and one on the right:

| Settings | Drawn once | Drawn three times |
|---|---|---|
| Default | correct | **previous icon still visible** |
| `D2D1_WIC_SVG_FASTPATH=0` | **previous icon still visible** | **previous icon still visible** |
| `D2D1_WIC_POOL=0` | correct | correct |
| Patch 0008, default settings | correct | correct |

Likely symptoms: icons with remains of another icon behind them. When Solid Edge sets the option bit is unknown (**MAC**).

Fix: patch 0008. Until then, `D2D1_WIC_POOL=0`. Source: `repro/d2d1_solid_edge_icon_order_repro.c`.

Test note for 6 and 7: Wine 9's shader compiler cannot compile the gradient part of the d2d1 shader, so gradients were stubbed out in the test build only. Gradients are untested here. The unmodified DLL with patches 0001 to 0007 does build.

### 8. Other wrapper points (CODE, need MAC)

| Where | What to check |
|---|---|
| `memdc_gl.c:555, 591` | Web panel child windows are parked at -32000, then all restored to 0,0 and shown. Original position and hidden state are lost. Check the Start Page and Discover when switching Backstage tabs. Fix by storing each window's rectangle and visibility. |
| `memdc_gl.c:1616` | Every layered popup with alpha of at least 1 becomes fully opaque. Check drag previews and fading tips. Test with `MEMDC_GL_INSTANT_POPUP=0`. |
| `memdc_gl.c:344` | At most 8 covers per 3D view. With more overlapping panels, 3D shows through the smallest. |
| `bufregion.c`, `br_ready` | If queried before an OpenGL context is current, "not available" is remembered forever. Only cache a failure when a context is current. |
| View cube, FlushWB and Codejock patches | They match exact bytes or addresses of the installed Solid Edge build. After a Siemens update they skip silently. Log one line per skipped patch even without debug. |

---

# Findings: setup and app

### 9. Names with a space are stored wrongly (REPRODUCED)

`setup.sh:91`. `read` splits on spaces as well as tabs. "Jan Peeters" with "KU Leuven" became name "Jan" and organisation "Peeters KU Leuven". An empty name with "KU Leuven" became name "KU" and organisation "Leuven". Each re-run saves the damaged values again.

Fix: read two lines. In `repo-fixes.patch`, tested with spaces, an empty name and an empty organisation. Users who already have wrong values must correct `config.conf` once.

### 10. Short Mac usernames break the app build (REPRODUCED)

`app/anonymize-prefix.py:158`. The username is replaced everywhere in the registry, also inside other words. With username `max`, `"MaximizeWindow"` became `"userimizeWindow"`. The final scan then finds "max" or "jan" inside normal Windows DLLs and stops, so `setup.sh` cannot build the app. A longer name like `gilles` passed.

Fix: replace only as a whole word, or inside `\users\NAME` and `/Users/NAME`. In the final scan, look for short names (under 5 characters) only in those path forms. Apply the same to line 210.

Accept when synthetic prefixes for `jan`, `max` and `gilles` all exit 0, `MaximizeWindow` is unchanged, and `C:\users\NAME` is still replaced.

### 11. Damaged downloads are never replaced (REPRODUCED)

`setup.sh:55, 223`. `download()` accepts any non-empty file. After a checksum failure the bad ZIP stays, so every re-run fails the same way. `install.sh:84` writes WebView2 straight to its final name, so an interrupted download is reused.

Fix: move a file with a wrong checksum aside before failing. Download WebView2 to `.part` first. Add checksums for Gecko and Selawik.

### 12. Updating can delete work or keep old DLLs (CODE)

- `build-dmg.sh --app` replaces the app without checking that it is closed. In Portable mode, the recommended one, the Windows drive is inside the app, so **settings and files saved on C: are lost**. Fix: refuse while Solid Edge runs, and in Portable mode move the old app aside, or ask, before replacing it.
- `setup.sh:243, 246` rebuilds the DLLs only when they are missing. After `git pull`, new C code is ignored unless `--rebuild` is used. Fix: rebuild when a source file is newer than the DLL.
- `build-dmg.sh:31`, `bench/run.sh:26`, `install-webview2.sh:39` and `install-keyshot.sh:39` stop Wine without checking for an open Solid Edge. Reuse the `pgrep` check from `d2d1-build/build.sh`.

### 13. Failures are silent (CODE)

- `app/launcher.sh:12, 485`: with `set -e`, a failing `apply-config.sh` closes the app without a message. Add an error trap that shows the existing alert with the log path. `start.sh` has the same problem.
- `install.sh:125`: a KeyShot failure aborts before `apply-config.sh`. The next run sees Solid Edge and reports it as installed. Make KeyShot optional: warn, continue, and retry on the next run.
- `WINEDEBUG=-all` and an ever-growing `start.log` give little to debug with. Add `SE_DEBUG=1` that enables `MEMDC_GL_DEBUG=1` and Wine errors, and rotate the log.

### 14. Smaller items (CODE)

- `d2d1-build/build.sh:47, 61` downloads code from another repo at `HEAD`. Pin it to a commit. Commit `d3fd326` (1 November 2026) worked in this review.
- `env.sh:39`: profiles override explicit values in `config.conf`, although `config.conf:5` says the opposite.
- `bench/run.sh:17`: `SE_TEST_FILE` is ignored when `block.par` is missing.
- `setup.sh:171`: the disk check does not see `SE_INSTALL_KEYSHOT=0` from `config.conf`.
- The MCP server and its C# bridge were read, not run. No clear bug found.

### 15. Long-term risk: Rosetta

The whole stack is Intel code. Apple states that [macOS 27 is the final release to support Rosetta](https://developer.apple.com/news/?id=w5ngl9k2) for general apps, with an exception for older, unmaintained games. Do not upgrade the working Mac to macOS 28 before someone has tested it. State this in the README.

---

# Order of work

1. Run the 5 minute test and write down the results.
2. Apply findings 1, 7 and 9 (patches ready; the patch for 7 includes 6), then 2 and 3.
3. Fix 5, then 10 to 13.
4. Look at 4, 8 and 14 only for symptoms that remain.

# Test checklist for the Mac

Note for each: OK or not, environment (Part, Sheet Metal, Assembly, Draft), and a screenshot if not OK.

- [ ] Draft: many vertical lines and dimensions. Pan and zoom slowly. No line disappears.
- [ ] Sketch: hover, select and deselect. Highlights appear and vanish at once.
- [ ] Ribbon, feature tree and dialogs: no blank, tiny or doubled icons.
- [ ] Two documents side by side: no flicker when switching.
- [ ] Resize the 3D window, then move the mouse over the model: no black or old background.
- [ ] Profiles `quality`, `balanced`, `fast`: 3D fills the window.
- [ ] Close Sketch in Synchronous Part, Sheet Metal, Assembly and inside Extrude. `docs/close-sketch.md` lists these as untested.
- [ ] Right-click inside a sketch opens a menu. The docs record one run where it did not.
- [ ] Start Page and Discover: right place, and gone after opening a document.
- [ ] Save, PDF export (portrait and landscape), quit within 10 seconds.
- [ ] `./opengl-wrapper/tests/run-memdc-test.sh` passes, and `./bench/run.sh` shows no large slowdown.

For a button that does nothing, record: exact button and environment, what should happen, and `start.log` from a run with `MEMDC_GL_DEBUG=1`.

# What this review could not cover

- No Mac, and Solid Edge was not run, so no list of broken buttons could be made. The installer ZIP is not needed for the fixes above.
- `dl.winehq.org` was blocked here. The d2d1 build used tag `wine-11.21` from Wine's GitHub mirror instead of the checksummed tarball.
- `tools/setrace.c`, `tools/stackscan.c`, `tools/tlbdump.cs` and the longer analysis documents in `docs/` were only skimmed.
- The DLL patches were tested on Linux only, not under MetalSharp Wine.

# Reproduction sources

`repro/` holds the test programs. The OpenGL ones load the wrapper as `segl.dll`, with `proxy.c` as a `wmgl_opengl32.dll` that forwards to the real OpenGL and counts presents, and an empty `winemetalgl.dll` so the wrapper takes its WineMetalGL path. Turn them into permanent tests in `opengl-wrapper/tests/` when applying the fixes.
