# Solid Edge 2026 Community Edition on macOS

Run **Siemens Solid Edge 2026 Community Edition** on Apple Silicon Macs using **MetalSharp Wine 17.0** (Wine `12.0-rc1` + MSync under Rosetta 2), with native Apple Metal GPU acceleration for both the Direct2D/Direct3D UI and the OpenGL 3D CAD viewport.

Based on [cryinkfly/Solid-Edge-on-Linux](https://codeberg.org/cryinkfly/Solid-Edge-on-Linux) and [JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes).

## Architecture

```
Solid Edge 2026 (Windows, x86_64)
 ├─ UI (Direct2D / SVG) ─► custom d2d1.dll (Wine 11.21 + nanosvg + shared D3D device + caches/pools)
 │                           └─► Mullion / DXMT (D3D10/11/DXGI) ──► Apple Metal
 ├─ 3D Viewport (OpenGL) ► opengl32.dll (opengl-wrapper, OpenGL on its own thread, trackpad gestures)
 │                           └─► wmgl_opengl32.dll (WineMetalGL 4.9.1) ──► Apple Metal
 ├─ Enhanced Tooltips ───► Wine Gecko 2.47.4 (mshtml)
 ├─ Start Page ──────────► Microsoft Edge WebView2 Runtime (Wine builtin D3D)
 ├─ Rendering (optional) ► KeyShot Studio 2025.1 (WineMetalGL 4.9.1 + DirectWrite HiDPI)
 │                           └─► GPU mode: keyshot-gpu (stand-ins for CUDA + OptiX) ──► Apple Metal
 └─ Runtime ─────────────► MetalSharp Wine 17.0 (Wine 12.0-rc1 + MSync via Rosetta 2)
```

## Quick Start

### One-command install

Open Terminal and run:

```bash
curl -fsSL https://raw.githubusercontent.com/GdeL441/solid-edge-macos/main/install-online.sh | bash
```

1. Installs Homebrew and Rosetta 2 if needed (prompts once for your Mac password).
2. Opens the free Siemens Community Edition download page and waits until `Solid_Edge_Community_2026_….zip` finishes downloading into `~/Downloads`.
3. Downloads **MetalSharp Wine 17.0** (SHA-256 verified) and **Wine Gecko 2.47.4**, builds `d2d1.dll`, `opengl32.dll`, `dwrite.dll` (for KeyShot), and `init-se-printer.exe` from source with `mingw-w64`, installs Solid Edge 2026 (+ KeyShot Studio 2025.1 by default), creates `/Applications/Solid Edge 2026.app`, cleans up build files, and launches Solid Edge.

### Manual setup (development)

```bash
git clone https://github.com/GdeL441/solid-edge-macos.git
cd solid-edge-macos
./setup.sh            # install into ./prefix (add --app for /Applications, --dmg for personal DMG)
./start.sh            # launch Solid Edge from ./prefix
```

Useful `./setup.sh` flags:
- `--app` — also create `/Applications/Solid Edge 2026.app` (prompts for **Installed** or **Portable** mode)
- `--installed` / `--portable` — imply `--app` and skip the prompt
- `--name <name>` / `--org <org>` — set full name and organization for document metadata (otherwise prompted during setup)
- `--dmg` — build `dist/SolidEdge2026-macOS.dmg` for your other Macs (**do not redistribute publicly**)
- `--rebuild` — force rebuilding `d2d1.dll`, `opengl32.dll`, `dwrite.dll`, KeyShot's GPU libraries, and `init-se-printer.exe` from source
- `--clean` — after `--app`, remove temporary build/installer files
- `--launch` — launch Solid Edge when finished

## Requirements

- **Apple Silicon Mac** (M1 or newer) running macOS 15 or newer. Tested only on an M4 Pro with 48 GB and macOS 27.3.1; other M chips and macOS 15 and 26 should work, but have not been tested. Intel Macs do not work.
- **Rosetta 2** (installed automatically if absent)
- **Homebrew** with `winetricks` and `mingw-w64` (installed automatically by `setup.sh`)
- **Free Siemens account** to download Solid Edge 2026 Community Edition (~5 GB)
- **Disk space:** ~45 GB free during setup (~22 GB afterward with KeyShot Studio 2025.1; ~17 GB prefix + ~4.7 GB runtime)
- **Time:** ~30–40 minutes on first install (mostly .NET Framework 4.8)
- **Rosetta 2 note:** This stack runs `x86_64` Windows binaries through Rosetta 2. Apple has announced [macOS 27 as the final release to support Rosetta 2](https://developer.apple.com/news/?id=w5ngl9k2) for general apps — do not upgrade a working Mac to macOS 28 before compatibility has been tested.

## Status & Fixes

Working: installation, launch, ribbon with full SVG icons, GPU-accelerated 3D viewport at full 2× Retina, ViewCube with labels, selection rectangle, hover highlighting, 2D Draft, sketch close + Profile Error Assistant, multi-tab MDI overlap isolation, Enhanced Tooltips, `View.SaveAsImage`, 1200 DPI PDF export, ISO Metric templates, KeyShot Studio 2025.1, MacBook trackpad gestures, importing STEP, Creo, STL and other CAD files, Mac keyboard (`Cmd` = `Ctrl`, right `Option` = `Alt`), and macOS folder links (`Documents`, `Desktop`, `Downloads`, drive `Z:` = `/`).

**Trackpad** (3D views and drafts, [docs/trackpad.md](docs/trackpad.md)): two fingers pan, a pinch zooms at the pointer, three fingers turn the model (3D only), and `Option` + two fingers turns it too. An external mouse works as before.

**File types** ([docs/file-import.md](docs/file-import.md)): STEP, Creo, Parasolid, IGES, SAT, JT, STL, OBJ, IFC, PLMXML, DWG and DXF files open. STL files are read in millimetres; saving is set to millimetres too, but that has not been tried in Solid Edge yet.

**Known limits:**
- 3MF and DGN files do not open (3MF can be saved). Saving as CATIA V4/V5 or DSTV is refused by the license.
- An STL comes in as one single face, so its faces and edges cannot be picked for measuring. Use a STEP file for that.
- Opening SolidWorks, Inventor, Revit, NX and CATIA files has not been tested.

| Issue | Root cause | Fix | Docs |
|---|---|---|---|
| Ribbon SVG icons missing | Wine's `d2d1.dll` lacks `DrawSvgDocument` | Custom `d2d1.dll` (Wine 11.21 + nanosvg + caches/pools) | `d2d1-build/` |
| KeyShot button and other icons blank or wrongly coloured | nanosvg ignores embedded pictures, clip paths and inherited gradient coordinates | `d2d1.dll` patch 0010 | `d2d1-build/tests/` |
| Massive thread/memory leak on UI icons | One D3D device per icon factory | Shared per-thread D3D10 device + shader cache + refcount fix | [docs/threads-and-hangs.md](docs/threads-and-hangs.md) |
| Missing ViewCube / selection rectangle | `view.dvx` checks Windows `CRITICAL_SECTION.LockCount` semantics | `MEMDC_GL_HUD_VIEW=fix` in `opengl-wrapper` | [docs/selection-rect-and-viewcube.md](docs/selection-rect-and-viewcube.md) |
| ViewCube text missing / garbled | WineMetalGL/Wine `wglUseFontOutlines` / `glu32` issues | Custom trapezoid tessellator in `opengl-wrapper/font_outlines.c` | `opengl-wrapper/` |
| Image export / thumbnails blank | WGL backends omit `PFD_DRAW_TO_BITMAP` | Hidden helper window + `glReadPixels` copy-back in `opengl-wrapper` | `opengl-wrapper/` |
| "Close Sketch" does nothing | Wine's `OleSetMenuDescriptor` returns `E_FAIL` on redundant unhook | `MEMDC_GL_OLEMENU=fix` in `opengl-wrapper` | [docs/close-sketch.md](docs/close-sketch.md) |
| Opening STEP / Creo files fails with "Template Not Found" | Wine's `StgOpenStorageOnILockBytes` returns `STG_E_INVALIDHEADER` for files that are not Solid Edge documents, so the import never starts | Solid Edge setting `UseILockByte=0` (uses `StgOpenStorage`) in `apply-config.sh` | [docs/file-import.md](docs/file-import.md) |
| STL files open 25.4 times too large | Solid Edge's own default unit for STL is inches | Millimetres for opening and saving in `SESTL.ini`, set once by `apply-config.sh` (a unit chosen later stays) | [docs/file-import.md](docs/file-import.md#5-stl-unit) |
| A selection shows hidden faces and edges | WineMetalGL drops the depth of the 3D view at each present | Depth is saved before a present and put back when needed (`MEMDC_GL_KEEP_DEPTH`, `MEMDC_GL_DEPTH_COPY_FIX`) | `opengl-wrapper/memdc_gl.c` |
| ViewCube ignores the mouse in a sketch | The part's view is missing from the table in which `view.dvx` looks up a view's parent | The wrapper adds the entry | [docs/selection-rect-and-viewcube.md](docs/selection-rect-and-viewcube.md) |
| Magenta flash when a part opens, magenta assembly previews | New WineMetalGL windows start without a picture; Solid Edge asks for more anti-aliasing samples than the GPU has | Fill new windows, keep the picture after the first presents, limit the sample count | `opengl-wrapper/memdc_gl.c` |
| Late hover highlight, slow size box, late digits, flickering command bar | Timers that restart at each mouse move, toolbar refreshes, and repeated layouts on the UI thread; WineMetalGL shows boxes over the 3D view after 250 ms | Replacements in `opengl-wrapper/ui_*.h` | [docs/ui-idle.md](docs/ui-idle.md) |
| Tiny text in the "Type to find tools" list | Wine's autocomplete gets no font from the rich edit box | The list uses the text size of its box | [docs/ui-idle.md](docs/ui-idle.md) |
| Uneven letter spacing in KeyShot | Wine fits letters to the pixel grid before Qt's 2.5x enlargement | `dwrite.dll` next to `keyshot.exe` draws them at their final size | [docs/keyshot-fonts.md](docs/keyshot-fonts.md) |
| KeyShot's text in another font (Tahoma) when it is started from a terminal with another language than US English | Wine answers "Selawik Light" where the registry says "Selawik", and Qt does not find that font | The same `dwrite.dll` gives Qt the registry's name | [docs/keyshot-fonts.md](docs/keyshot-fonts.md#wrong-font-outside-us-english) |
| KeyShot's menu bar cut off or an empty band after a new window size, a portrait picture or full screen | Wine and macOS keep different sizes for the window | `dwrite.dll` keeps the two equal and the window on the screen; `app/dock-name.c` moves the drawing along | [docs/keyshot-window.md](docs/keyshot-window.md) |
| White beside KeyShot's window while it is resized, light line along its menus | macOS and Wine fill new parts with the Mac's white window colour | Dark grey with KeyShot's dark theme (`app/dock-name.c`) | [docs/keyshot-window.md](docs/keyshot-window.md#white-beside-the-window-during-a-drag-light-line-along-menus) |
| Exit hang (`Edge.exe` stays alive) | Static destructors call GL after `ExitProcess` stops worker threads | FLS + `RtlDllShutdownInProgress` guard (`MEMDC_GL_EXIT=1`) | [docs/exit-hang.md](docs/exit-hang.md) |
| Selected buttons in command bars solid blue | Wine's theme (`aero.msstyles`) paints pressed buttons `#2979FF` with white text | Recolour that picture in the prefix's copy: `#CCE4F7`, border `#005499`, black text, as on Windows | `apply-config.sh` |
| Slow startup (~50 s) / ConcRT spin-wait | Wine builtin `concrt140.dll` livelocks Codejock `parallel_for`; native `concrt140.dll` deadlocks `NtFlushProcessWriteBuffers` under Rosetta 2; Codejock `AllocBitmap` grows icon atlas by +1 slot | Native `concrt140=native,builtin` for `Edge.exe`, serialized `NtFlushProcessWriteBuffers` (`MEMDC_GL_FLUSH_WB=1`), chunk-grow `AllocBitmap` hook (`MEMDC_GL_XTP_ATLAS=1`), disabled `winemenubuilder.exe`, warm `wineserver` (`SE_WINESERVER_PERSIST=300`) | `opengl-wrapper/memdc_gl.c`, `apply-config.sh` |
| 3D viewport bleeding over 2D Draft / stale gray box on active 3D tab | `CAMetalLayer` ignores Win32 sibling Z-order; Wine skips `EVENT_OBJECT_REORDER` on `HWND_TOP` | Disjoint `HRGN` `MemDcGLCover` holes + 3-stage settle timer + focus & active-render reconciliation + empty `WM_PAINT` | `opengl-wrapper/memdc_gl.c` |
| WebView2 missing / blank | Solid Edge requires WebView2 and ignores env var flags | Silent install + policy flags + Wine builtin D3D override for `msedgewebview2.exe` | `install-webview2.sh` |
| Floating menus cover other Mac apps | Mac driver keeps topmost windows floating when inactive | `WindowsFloatWhenInactive=none` | `install.sh` |

## Performance & Enabled Optimizations

Frame rates while the model moves, measured in Solid Edge on an Apple M4 Pro with a 120 Hz display, at full 2× Retina (24 December 2026, see [docs/frame-rate.md](docs/frame-rate.md)):

| Model | Before | Now |
|---|---|---|
| JigSaw sample (about 1,200 draws per frame) | about 75 fps | **120 fps** |
| Large assembly (about 2,300 to 2,500 draws per frame) | 54 to 62 fps | **mostly 85 to 90 fps**, 108 at best |

The number of parts and faces in view sets the frame rate, not the resolution: the time goes into describing a frame, not into the GPU.

The scripted benchmark `./bench/run.sh` measures something else: the time per 10° step of an orbit, driven from outside Solid Edge. Its last recorded run (20 December 2026, `block.par`) took **27.8 ms** per step (median), against 417.1 ms with MetalSharp Wine 11.0. It has not been repeated since the changes above. All runs are in [docs/performance-log.md](docs/performance-log.md).

All of the following optimizations are enabled automatically by default:
- **MSync (`WINEMSYNC=1`):** Mach-semaphore thread synchronization built into MetalSharp Wine 17.0.
- **Mullion (`DXMT`) + persistent shader cache:** `MULLION_SHADER_CACHE_PATH` points to `drive_c/windows/temp/metal-cache`. (Mullion does not read `MTL_SHADER_CACHE_PATH` or `DXMT_METAL_CACHE_PATH`. Its message "Failed to set Metal cache path, fallback to system default" is about a separate path that it builds itself, and is harmless.)
- **WineMetalGL 4.9.1:** Direct OpenGL → Apple Metal rendering with `WINEMETALGL_EMULATE_MODES=0` and `WINEMETALGL_EXTENSIONS_LENGTH=0`.
- **OpenGL on its own thread:** Solid Edge describes the next frame while WineMetalGL still draws (`MEMDC_GL_THREAD`), and the wrapper answers frequent questions about OpenGL's state from memory (`MEMDC_GL_QUERY_CACHE`, `MEMDC_GL_THREAD_ANSWERS`). Drafts stay on the UI thread, where they are faster.
- **Faster interface ([docs/ui-idle.md](docs/ui-idle.md)):** highlights while the mouse moves, a size box and typed digits that show at once, fewer toolbar refreshes and command bar layouts, quick window messages in sketches, and a tooltip page and the start page's browser loaded ahead of time.
- **`opengl-wrapper` fast paths:** Window-DC `glFinish()` → `glFlush()` (`SE_FAST_FINISH=1`), `lazy_memdc`, `readpix_cache`, `fast_bgr`, `wmgl_coalesce`, `colorkey_fix`, shadow suppression, and zero-overhead active cover reconciliation.
- **Custom `d2d1.dll` (patches 0001–0010):** nanosvg support, shared per-thread D3D10 device, 2048-entry / 128 MB hash-indexed zero-copy SVG raster LRU cache (4 MB max entry), CPU WIC SVG fast-path, 128-entry / 64 MB WIC GPU pool with idle staging reclamation, lazy staging readback, 16-entry / 64 MB `BindDC` pool, deferred WIC state flush, and pooled target clear.
- **Crisp 2× Retina UI & fonts:** Native macOS `RetinaMode`, `UseNotchArea=y` plus maximized `EngineFrame` border alignment (`MEMDC_GL_MAXFRAME_FIX=1`, so maximized windows fill the exact macOS work area directly below the menu bar on notched MacBooks), Microsoft **Selawik** (plus DirectWrite/WebView2 `Segoe UI` and `Calibri` TTF aliases generated from Selawik), ClearType smoothing, and `FREETYPE_PROPERTIES="truetype:interpreter-version=40"`.
- **Snappy Win32 UI:** `MenuShowDelay=0`, `DragFullWindows=0`, disabled menu/combo animations, `SEFadingContextToolbar=0`, `ENABLE_QUICKBAR_TRANSLUCENCY=0`, threaded MRU thumbnails, instant radial menu flash, and `EnableLocatePerformanceFix=1`.
- **Startup optimizations:** Scoped native Microsoft `concrt140.dll` for `Edge.exe`, serialized `ntdll!NtFlushProcessWriteBuffers` (`MEMDC_GL_FLUSH_WB=1`), chunk-grown Codejock ribbon icon atlas (`MEMDC_GL_XTP_ATLAS=1`), disabled `winemenubuilder.exe`, disabled Product Excellence telemetry, and persistent warm `wineserver` (`SE_WINESERVER_PERSIST=300`).
- **KeyShot Studio 2025.1:** Direct WineMetalGL 4.9.1 (no CAD wrapper), Qt `fontengine=directwrite`, HiDPI scaling (`SE_KEYSHOT_SCALE=2.5`), rendering on the Mac's GPU (next section), and disabled auto-update checks.

## KeyShot on the GPU

KeyShot renders on a GPU only through NVIDIA's CUDA and OptiX. This project replaces those libraries with its own, which do the work with Apple's Metal. KeyShot shows its **GPU** button, and the 3D view, renders and **Denoise** run on the Mac's GPU.

| Measured on an M4 Pro, small assembly | Time |
|---|---|
| One pass (one sample per pixel) at 1920 × 1080 | 34 ms |
| Render at 7680 × 4320 with 64 samples, without Denoise | 45 s (earlier version; the latest has not been measured) |

- **Switch:** on by default. Add `SE_KEYSHOT_GPU=0` to `config.conf` to render on the CPU only.
- **KeyShot version:** only 2025.1 (14.0.1.2), the one that comes with Solid Edge 2026.
- **Mac:** the same as for the rest of this project. M1 and M2 have no ray tracing hardware (it starts with M3), so expect them to be clearly slower.
- **Limits:** no motion blur, and of several materials within one shape only the first is used.
- **App in `/Applications`:** GPU mode works there too. The first start after an install or update takes about 10 seconds longer. If the DMG reached another Mac by download or AirDrop, macOS puts its files in quarantine, and KeyShot renders on the CPU there.

If GPU mode cannot work on a Mac, it stays off, `./apply-config.sh` (or the app's `start.log`) says why, and KeyShot renders on the CPU. Details, all limits and tests: [docs/keyshot-gpu.md](docs/keyshot-gpu.md).

## Configuration (`config.conf`)

Edit `config.conf` (for `./start.sh`) or `~/Library/Application Support/SolidEdge2026/config.conf` (Installed app mode), then restart Solid Edge:

| Variable | Default | Effect |
|---|---|---|
| `SE_PERF_PROFILE` | `quality` | `quality` = full 2× Retina UI (`192` DPI) + 2× Retina 3D viewport; `balanced` = compatibility alias for `quality`; `fast` = `144` DPI + faster Solid Edge View options (keeps 2× Retina viewport) |
| `SE_RETINA_UI` | `1` | Native macOS `RetinaMode`, Selawik fonts, and HiDPI scaling |
| `SE_DPI` | `192` | UI DPI when `SE_RETINA_UI=1` (`192` = 200%, or `144` = 150% under `SE_PERF_PROFILE=fast`) |
| `SE_RETINA_VIEWPORT` | `1` | Render the 3D CAD viewport and ViewCube at full 2× Retina resolution (`0` is ignored on WineMetalGL) |
| `SE_FAST_FINISH` | `1` | Convert window-DC `glFinish()` stalls to `glFlush()` |
| `SE_STANDARD` | `"ISO Metric"` | Default drafting/drawing template standard (`ISO Metric`, `DIN Metric`, `ANSI Inch`, etc.) |
| `SE_INSTALL_KEYSHOT` | `1` | Install bundled KeyShot Studio 2025.1 during setup |
| `SE_KEYSHOT_SCALE` | `2.5` | KeyShot Qt HiDPI scale factor when `SE_RETINA_UI=1` |
| `SE_KEYSHOT_GPU` | `1` | KeyShot renders and denoises on the Mac's GPU ([docs/keyshot-gpu.md](docs/keyshot-gpu.md)); `0` = CPU only |
| `SE_USER_NAME` | `""` | Full name stored in Solid Edge document properties (`Owner`, `RegisteredOwner`, `Options-UserInfo`); prompted during setup if blank |
| `SE_ORGANIZATION` | `""` | Organization/university stored in Solid Edge metadata (`Company`, `RegisteredOrganization`); optional, prompted during setup if blank |
| `SE_WINESERVER_PERSIST` | `300` | Seconds to keep `wineserver` warm after closing Solid Edge for faster relaunches (`0` = disabled) |
| `SE_DOCK_NAME` | `1` | Show "Solid Edge 2026" and "KeyShot" in the Dock, menu bar and app switcher (`0` = the Dock shows "wine", and KeyShot's dark background and a part of its window fix are off) |
| `SE_DEBUG` | `0` | Set to `1` to enable `MEMDC_GL_DEBUG=1` and Wine error logging (`WINEDEBUG=-all,err+all`) in `start.log` |

Wrapper switches for tests, set in front of `./start.sh` (all fixes are on by default; the table shows the value that turns one off or changes it):

| Variable | Effect |
|---|---|
| `MEMDC_GL_SIZEGRIP_FIX=0` | Do not redirect the status bar's corner size grip to the main window |
| `MEMDC_GL_HIDE_COVERED=0` | Do not hide a fully covered document at once (WineMetalGL then masks it after 250 ms) |
| `MEMDC_GL_TEX_SEED=0` | Upload bitmaps with `glDrawPixels` instead of a reused texture |
| `MEMDC_GL_PBO_READ=0` | Read bitmaps back without a pixel buffer |
| `MEMDC_GL_HANGLOG=500` | Write to `start.log` where the UI thread is (`module+offset`) whenever it is busy for more than 500 ms |
| `D2D1_SVG_IMAGES=0` | Draw SVG icons with nanosvg alone, without embedded pictures, clip paths and shared gradients |
| `MEMDC_GL_GECKO_SHORTPATH=0` | Disable the `xul.dll` `GetShortPathNameW` 2-level LRU cache (Enhanced Tooltips freeze fix) |
| `MEMDC_GL_IDLE_PEEK=0`, `MEMDC_GL_IDLE_WALK=0`, `MEMDC_GL_IDLE_QUIET=0` | Disable one part of the faster toolbar refresh and idle work ([docs/ui-idle.md](docs/ui-idle.md)) |
| `MEMDC_GL_HOVER_TIMER=0` | Let commands wait until the mouse stops before they highlight, as Solid Edge does by itself ([docs/ui-idle.md](docs/ui-idle.md)) |
| `MEMDC_GL_HOLE_DELAY=250` | Show boxes over the 3D view (the size box) after 250 ms, as WineMetalGL does, not after 15 |
| `MEMDC_GL_SHOW_AGAIN=0` | Do not flush a window once more after it painted (typed digits may show late) |
| `MEMDC_GL_VIEW_COPY_LATER=0` | Let render.dll copy the 3D view to the window's GDI pixels after every redraw |
| `MEMDC_GL_TOOLTIP_WARM=0` | Do not load a tooltip page in the background after the start; the first big tooltip then opens slower |
| `MEMDC_GL_WEB_EARLY=0` | Start the browser of the start page when Solid Edge asks for it, not while it is still loading |
| `MEMDC_GL_SKETCH_HOOKS=1` | Let ole32 keep its message hooks while a sketch is open; every window message is then slower |
| `MEMDC_GL_BAR_LATER=0` | Lay out the command bar before the box for a size opens, not after |
| `MEMDC_GL_TRACKPAD=0` | No trackpad gestures in 3D views and drafts (two fingers pan, pinch zooms, three fingers turn; [docs/trackpad.md](docs/trackpad.md)) |
| `MEMDC_GL_TRACKPAD_TWO`, `MEMDC_GL_TRACKPAD_THREE` | What two and three fingers do: `pan`, `turn` or `0` |
| `MEMDC_GL_PANEL_HOLD=0` | Let the command bar paint each step when a group of options comes or goes (it then flickers) |
| `MEMDC_GL_SUGGEST_FONT=0` | Leave the "Type to find tools" list in Wine's small font |
| `MEMDC_GL_TRACE_UI=1` | Write a timeline of the UI thread to `logs/start.log`, to find out what is slow ([docs/ui-idle.md](docs/ui-idle.md)) |
| `MEMDC_GL_ONSCREEN_FIX=0` | Let Solid Edge rebuild the command bar window for each group of buttons, as it does by itself with a menu bar and a Dock |
| `MEMDC_GL_FAST_APPBAR=0` | Disable fast-returning `SHAppBarMessage(ABM_GETSTATE/ABM_GETAUTOHIDEBAR)` in `ToolkitPro` |
| `MEMDC_GL_FAST_HILITE=0` | Disable GPU stencil→`GL_TEXTURE_RECTANGLE` transfer and same-size `glCopyTexImage2D` reuse for 3D hover highlights (`2` forces it for any caller) |
| `MEMDC_GL_FAST_BUFREGION=0` | Query GL state from the backend on every buffer-region blit instead of using tracked per-context state |
| `MEMDC_GL_EARLY_PRESENT=0` | Show a front-buffer flush that was put off by that window (hover highlight) from a timer only, not right after the message |
| `MEMDC_GL_WMGL_COALESCE_MS=4` | Coalescing window (1–33 ms) for front-buffer swaps when `MEMDC_GL_WMGL_COALESCE` is enabled |
| `MEMDC_GL_XTP_FAST_PANEL=0` | Disable ToolkitPro task-panel animation / `WM_PRINT` preview elimination (first-tool hang fix) |
| `MEMDC_GL_FAST_RENDER_KEYS=0` | Disable 25 ms `GetAsyncKeyState` caching in `render.dll` |
| `MEMDC_GL_FAST_DRAWPIX=0` | Disable reusable-texture fast path for `glDrawPixels` (Dimension label / overlay lag fix) |
| `MEMDC_GL_DEPTH_CACHE=0` | Disable full-viewport depth readback caching for `glReadPixels(GL_DEPTH_COMPONENT, GL_FLOAT)` |
| `MEMDC_GL_DEPTH_COPY_FIX=0` | Do not keep depth that is copied into the window right after a present (a new selection then shows hidden faces and edges) |
| `MEMDC_GL_KEEP_DEPTH=0` | Let the depth of the 3D view get lost at each present, as WineMetalGL does (a selection can then show hidden faces and edges until the view moves); `2` logs when it is saved and put back |
| `MEMDC_GL_SAMPLES_FIX=0` | Pass on anti-aliasing levels the GPU does not have (assembly previews are then saved as plain magenta) |
| `MEMDC_GL_NEW_WINDOW_FILL=0` | Do not fill a new OpenGL window with the window color (it can then show magenta until Solid Edge draws in it) |
| `MEMDC_GL_THREAD=0` | OpenGL runs in between Solid Edge's own work again, not next to it on a second thread ([docs/frame-rate.md](docs/frame-rate.md)) |
| `MEMDC_GL_THREAD_ANSWERS=0` | Solid Edge's questions whether a texture or display list exists always go to OpenGL, and wait for that thread |
| `MEMDC_GL_THREAD_LOG=1` | Writes what that thread did per 120 frames to `logs/start.log`; `2` also lists what Solid Edge waited for |
| `MEMDC_GL_QUERY_CACHE=0` | Asks WineMetalGL which vertex buffer is bound before each draw, not the wrapper's memory |
| `MEMDC_GL_KEEP_FRAMES=<n>` | Keep the picture in the window after the first n presents at each window size (default 16, 0 = off; a part that opens can then flash magenta) |

KeyShot switches for tests, also set in front of `./start.sh` (they do not work from `config.conf`):

| Variable | Default | Effect |
|---|---|---|
| `SE_KS_FONTNAME` | on | `0` = leave the font name to Wine ([docs/keyshot-fonts.md](docs/keyshot-fonts.md)) |
| `SE_KS_WINDOW` | on | `0` = do not keep the sizes of KeyShot's window equal ([docs/keyshot-window.md](docs/keyshot-window.md)) |
| `SE_KS_BACKGROUND` | on | `0` = white background while resizing, also with KeyShot's dark theme |
| `SE_KS_SIZELOG` | off | `/full/path/sizes.log` = write every size of KeyShot's windows to that file |

`./opengl-wrapper/tests/run-memdc-speed.sh` compares the bitmap transfers without starting Solid Edge.
`./opengl-wrapper/tests/run-cache-test.sh` checks the depth cache, the depth copied for a selection and kept after a present, the anti-aliased preview and the fast `glDrawPixels`, `./d2d1-build/tests/run-svg-test.sh` the SVG icons.

Run `./apply-config.sh` after upgrading or changing DLLs (with Solid Edge closed). Re-running `./apply-config.sh` is an instant no-op when already up to date.

## Repository Structure

| Path | Description |
|---|---|
| `install-online.sh` | One-command installer (clones/downloads repo, runs `./setup.sh --app --clean --launch`) |
| `setup.sh` | Automated setup (Rosetta, Homebrew, MetalSharp Wine 17.0, Gecko 2.47.4, custom builds, install, app/DMG) |
| `install.sh` | Prefix setup (.NET 4.8, Windows 11, Mac keys, Mullion, custom `d2d1.dll`, WebView2, VC++ 2022, Solid Edge, KeyShot) |
| `env.sh`, `config.conf`, `apply-config.sh`, `start.sh` | Shared MetalSharp 17.0 environment, user config, idempotent prefix sync, and launcher |
| `install-fonts.sh`, `install-webview2.sh`, `install-keyshot.sh`, `set-standard.sh` | Modular installers for Selawik fonts, WebView2 Runtime, KeyShot Studio 2025.1, and default templates |
| `build-dmg.sh`, `app/` | App bundle builder, native Cocoa open-document delegate (`SolidEdge2026.m`), `launcher.sh`, `wait-window.js`, `uninstall.sh`, `create-icon.sh`, `anonymize-prefix.py`, `dock-name.c` + `build-dock-name.sh` + `loader-names.sh` (names in the Dock, KeyShot's background and window) |
| `opengl-wrapper/` | `opengl32.dll` wrapper in front of `wmgl_opengl32.dll` (WineMetalGL 4.9.1): `memdc_gl.c`, `gl_thread.h` (OpenGL thread), `ui_*.h` (interface speed), `ui_pad*` (trackpad), `bufregion.c`, `font_outlines.c`, tests |
| `d2d1-build/` | Custom Wine 11.21 `d2d1.dll` build script + patches 0002–0010, icon test |
| `keyshot-fonts/` | `dwrite.dll` for KeyShot (even letter spacing, font name, window size), tests |
| `keyshot-gpu/` | KeyShot on the Mac's GPU: stand-ins for CUDA, OptiX and Open Image Denoise (`src/`), translator to Metal (`translate/`), test, tools |
| `bench/run.sh` | Automated 3D orbit & command responsiveness benchmark (logs to `docs/performance-log.md`) |
| `mcp/` | MCP server (`solidedge_mcp.py`), persistent C# COM bridge (`bridge/sebridge.cs`), and capture/input helper (`capture/`) |
| `tools/` | `init-se-printer.c` (1200 DPI PDF printer setup), `setrace.c`, `stackscan.c`, `seauto.cs`, `tlbdump.cs` |
| `docs/` | Technical notes, bug analyses, [App & DMG Guide](docs/dmg-guide.md), and [Performance Log](docs/performance-log.md) |
| *gitignored:* `installer/`, `runtime/`, `downloads/`, `prefix/`, `dist/`, `logs/` | Local installer, MetalSharp Wine 17.0 + Gecko, prefix, DMG, and logs |

## App Bundle, DMG, Tests & MCP

- **App / DMG details:** See [docs/dmg-guide.md](docs/dmg-guide.md) (Installed vs. Portable modes, anonymization, uninstalling).
- **OpenGL wrapper tests** (in `opengl-wrapper/tests/`): `run-memdc-test.sh` (drawing into bitmaps), `run-gl-thread-test.sh` (OpenGL thread), `run-query-test.sh` (answers from memory), `run-ui-idle-test.sh` (interface and trackpad), `run-ui-web-test.sh` (start page browser)
- **Performance benchmark:** `./bench/run.sh <label>`
- **MCP server (AI automation):** See [mcp/README.md](mcp/README.md).

## Legal & Credits

- **Do not redistribute built DMGs publicly** — they contain Siemens Solid Edge and your personal Community license file.
- Built on [MetalSharp Wine](https://github.com/metalsharp/MetalSharp-Wine) (Wine `12.0-rc1`, MSync, Mullion, WineMetalGL `4.9.1`), [Wine](https://www.winehq.org/), [nanosvg](https://github.com/memononen/nanosvg), [Selawik](https://github.com/microsoft/Selawik), [Intel Open Image Denoise](https://www.openimagedenoise.org/), [JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes), and [cryinkfly/Solid-Edge-on-Linux](https://codeberg.org/cryinkfly/Solid-Edge-on-Linux).
- Solid Edge is a trademark of Siemens. KeyShot is a trademark of Luxion. Not affiliated with Siemens, Luxion, NVIDIA, Intel, Microsoft, or Apple.
