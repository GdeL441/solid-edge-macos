# Solid Edge Community 2026 on macOS (Wine Compatibility Layer)

Port of [cryinkfly/Solid-Edge-on-Linux](https://codeberg.org/cryinkfly/Solid-Edge-on-Linux) for macOS on
Apple Silicon. Solid Edge runs as a Windows application under Wine, with Wine itself running as x86_64 via Rosetta 2.
Everything runs on the GPU: UI (Direct2D/Direct3D) via DXVK → MoltenVK → Metal, 3D viewport (OpenGL) via
Mesa-Zink → Vulkan → MoltenVK → Metal.

## Quick Start: One Command

Open Terminal (Applications → Utilities → Terminal), paste this line, and press Enter:

```bash
curl -fsSL https://raw.githubusercontent.com/JustNotesa/solid-edge-macos/main/install-online.sh | bash
```

Nothing else is required — except two things the script will prompt you for:

1. It asks how Solid Edge should be set up: **Installed** (Enter, recommended — settings are preserved across
   updates, and an uninstaller app is provided) or **Portable** (everything lives inside the app bundle; deleting
   the app removes everything).
2. It opens the **Siemens website**. Register there for free and download **“Solid Edge Community Edition”**
   (`Solid_Edge_Community_2026_….zip`, ~5 GB). Simply leave the file in **Downloads**.
3. Terminal waits until the download finishes, then continues automatically (~30 minutes).
4. At the end, **“Solid Edge 2026” is in your Applications folder** and launches automatically.

The script may ask once for your Mac password (for Homebrew and/or Rosetta 2, if not already installed).
Requirements: Mac with Apple Silicon, ~40 GB free disk space during installation (~15 GB afterward).
If something goes wrong: simply run the command again — completed steps are skipped.

If you prefer to clone manually: `git clone https://github.com/JustNotesa/solid-edge-macos.git && cd solid-edge-macos && ./setup.sh --app`
(options: `./setup.sh --help`). Background details: [ANLEITUNG-DMG.md](ANLEITUNG-DMG.md).

## Status (2026-11-02)

Working: installation, launch, ribbon with all icons, GPU-accelerated 3D viewport, view cube with
labels, selection rectangle, hover highlighting, dimension values, context menus, closing sketches incl.
Profile Error Assistant, image export (`View.SaveAsImage`), ISO Metric templates, Mac keyboard, opening/saving in
Mac folders, DMG for other Macs. Known gap: start page (“Start”/“Learn”) remains blank.

| Issue | Cause | Solution | Details |
|---|---|---|---|
| 3D viewport blank | Solid Edge needs OpenGL ≥ 3.2 *compatibility profile*, macOS only has 2.1 or Core | Mesa 22.0.3 Zink (GDI output, no `nullDescriptor` needed) + renaming shader variable `sampler` (reserved in Metal) | `install-opengl.sh`, “OpenGL Experiments” below |
| UI crashes | Wine's Direct3D only supports feature level 9_3, Direct2D needs 10_0 | DXVK + d2d1 with corrected release order | “Graphics: why DXVK + patch” |
| Icons missing | Wine's d2d1 does not support SVG | d2d1 with nanosvg from [JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes) | `d2d1-build/` |
| 2,000 threads, 48 GB memory, hangs | One D3D device per icon, which DXVK 1.10.3 never releases due to a reference cycle | Custom d2d1 with one shared device per thread (without loader-lock deadlock) | `docs/threads-und-haenger.md` |
| Image export / thumbnails blank | Mesa cannot draw into bitmaps (`PFD_DRAW_TO_BITMAP`) | opengl32 wrapper renders into a hidden window and copies back | `opengl-wrapper/` |
| No view cube, no selection rectangle | `view.dvx` checks `CRITICAL_SECTION.LockCount` with Windows semantics; Wine counts differently → HUD disabled | Wrapper removes the check on load (`MEMDC_GL_HUD_VIEW=fix`) | `docs/rechteck-und-wuerfel.md`, `docs/lockcount-scan.md` |
| View cube text / dimension values missing | Mesa's `wglUseFontOutlines` is a stub, Wine's glu32 tessellation is buggy | Custom implementation with custom polygon tessellation | `opengl-wrapper/font_outlines.c` |
| “Close Sketch” does nothing | Wine's `OleSetMenuDescriptor` returns `E_FAIL` on the second unhook | Wrapper intercepts this exact case (`MEMDC_GL_OLEMENU=fix`) | `docs/skizze-schliessen.md` |
| Exit hangs (window gone, Edge.exe and Dock icon remain) | render.dll destroys its GL contexts only in `DLL_PROCESS_DETACH`; Mesa waits on its worker thread, which `ExitProcess` has already terminated | Wrapper detaches GL from Mesa on process exit (default; `MEMDC_GL_EXIT=0` disables) | `docs/beenden-haenger.md` |
| WebView2 missing / options ignored | Solid Edge requires WebView2, ignores environment variable | Install runtime silently, set options via policy | `install-webview2.sh` |
| Menus float above other apps | Wine's Mac driver keeps “always on top” windows on top even in the background | `WindowsFloatWhenInactive=none` | `install.sh` |

## Structure

| Path | Contents |
|---|---|
| `install-online.sh` | One-command installer (downloads the project, runs `setup.sh --app --aufraeumen --starten`) |
| `setup.sh` | Setup: checks, downloads, DLLs (release or `--selbst-bauen`), installation, app/DMG |
| `install.sh`, `install-opengl.sh`, `install-webview2.sh`, `set-standard.sh` | Actual installation into the Wine prefix |
| `env.sh`, `start.sh` | Environment, launch without app bundle |
| `app/` (`launcher.sh`, `warten.js`, `deinstallieren.sh`, `Info.plist`, `Deinstallieren-Info.plist`, `prefix-anonymisieren.py`, `icon-erzeugen.sh`), `build-dmg.sh` | App bundle (shipped small; Wine and prefix are added on first launch, installed or portable), uninstaller app, and DMG |
| `opengl-wrapper/` | Custom opengl32 wrapper in front of Mesa (source, `build.sh`, tests) |
| `d2d1-build/` | Custom d2d1.dll built from Wine 11.21 sources + patches |
| `patches/` | Small byte patches (Mesa `sampler`, d2d1 release order) |
| `mcp/`, `tools/` | MCP server for controlling Solid Edge via AI assistants (COM, window capture, input), diagnostics |
| `docs/` | Analysis reports for individual bugs |
| `mesa-test.sh` | Test runs with diagnostic switches |
| *not in repo:* `installer/`, `runtime/`, `prefix/`, `dist/` | Created during setup (Siemens installer, Wine/DXVK/Mesa, prefix, DMG) |

## Usage (Development)

```bash
git clone https://github.com/JustNotesa/solid-edge-macos.git && cd solid-edge-macos && ./setup.sh
```

```bash
./start.sh
```

- `./setup.sh --app` also places the app in /Applications, `--dmg` builds a DMG for other Macs you own
  (personal data is stripped; **do not distribute publicly** — it contains Solid Edge and the license),
  `--selbst-bauen` builds the two DLLs from source (requires `brew install mingw-w64`).
- App mode: `--app` prompts in Terminal (Enter = Installed); `--installiert` or `--portabel` (which imply
  `--app`) set it without prompting. Details: [ANLEITUNG-DMG.md](ANLEITUNG-DMG.md) Section 2.
- Opening/saving files: In the Solid Edge dialog use “Documents”, “Desktop”, or “Downloads” (= the Mac folders
  of the same name) or any path via `Z:\Users\<name>\…`.
- Full guide: [ANLEITUNG-DMG.md](ANLEITUNG-DMG.md).

## Configuration, Sharp Fonts & Performance (`config.conf`)

Settings live in `config.conf` (for `./start.sh`) or `~/Library/Application Support/SolidEdge2026/config.conf` (Installed app mode; restart Solid Edge after editing):

| Variable | Default | Effect |
|---|---|---|
| `SE_PERF_PROFILE` | `quality` | Presets for sharpness vs. throughput. `quality` (default) keeps full 2× Retina UI (`192` DPI) and full 2× Retina 3D viewport (`SE_RETINA_VIEWPORT=1`). Opt-in presets: `balanced` (`SE_RETINA_VIEWPORT=0`), `fast` (`SE_RETINA_VIEWPORT=0`, `SE_DPI=144`, plus `apply-config.sh` disables floor reflection, highlight glow, and dynamic VHL). |
| `SE_RETINA_UI` | `1` | Enables Wine macOS `RetinaMode` at `SE_DPI` (`192` = 200%), base `WindowMetrics` for Wine DPI scaling, and `~ HIGHDPIAWARE` so UI text and `nanosvg` ribbon icons render at 2× Retina. |
| `SE_DPI` | `192` | UI DPI when `SE_RETINA_UI=1` (`192` = 200%, `144` = 150%). |
| `SE_GL_BACKEND` | `mesa` | 3D OpenGL backend: `mesa` (Mesa 22.0.3 Zink → MoltenVK → Metal; faster than WineMetalGL 4.1.0 at full 2× Retina in `bench/run.sh`) or `winemetalgl` (WineMetalGL 4.1.0 → Apple Metal directly). |
| `SE_RETINA_VIEWPORT` | `1` | **Default on (`1`):** renders the 3D CAD viewport and ViewCube at full 2× Retina resolution alongside the UI. Note: on Mesa 22.0.3, `0` (`1×`) triggers CPU upscaling in Wine GDI during `StretchDIBits` (`stretch_ms` peak jumps substantially). |
| `SE_FAST_FINISH` | `1` | Converts window-DC `glFinish()` pipeline stalls in `Visual.dll!uglCopyBuffer` into `glFlush()` (`MEMDC_GL_FAST_FINISH=1`). |
| `SE_VULKAN_ICD` | `moltenvk` | Vulkan driver used by Zink/DXVK: `moltenvk` (default) or `kosmickrisp` (experimental Mesa KosmicKrisp Vulkan 1.4 over Metal 4 when unpacked under `runtime/kosmickrisp-x86_64/`). |

Additional defaults & optimizations applied automatically by `set-standard.sh`, `install-fonts.sh`, `apply-config.sh`, `env.sh`, `app/launcher.sh`, and `d2d1-build/`:
- **Drafting standard & Solid Edge View defaults:** New prefixes default to **`ISO Metric`** templates (`SE_STANDARD="ISO Metric"`), while all Solid Edge in-app View options (`Options-View`) stay at factory defaults under `SE_PERF_PROFILE=quality`.
- **Responsive Win32 menus & UI + SVG raster cache:** `apply-config.sh` sets `MenuShowDelay=0`, `DragFullWindows=0`, and disables sluggish menu/combo animations (`UserPreferencesMask`). `d2d1.dll` (`d2d1-build/patches/0003-d2d1-svg-raster-cache.patch`) caches 256 premultiplied BGRA SVG icon rasters globally and reuses one `NSVGrasterizer` across Solid Edge's per-icon factory churn (`D2D1_SVG_CACHE=1`).
- **Sharp UI fonts:** Installs **Microsoft Selawik** (`microsoft/Selawik`, metric-compatible with `Segoe UI`, no 1-bit bitmap strikes), maps `Segoe UI` / `Tahoma` / `MS Shell Dlg` / `MS Sans Serif` to Selawik, enables ClearType smoothing (`FontSmoothingType=2`, `FontSmoothingGamma=1400`), and sets `FREETYPE_PROPERTIES="truetype:interpreter-version=40"`.
- **MoltenVK / DXVK / Zink / Wrapper tuning:** Sets `ZINK_DESCRIPTORS=lazy`, async MoltenVK queue/fence/fast-math flags (`MVK_CONFIG_*`, `MVK_CONFIG_LOG_LEVEL=1`), `DXVK_ASYNC=1` with `dxvk.conf` (`dxvk.enableAsync = True`, `maxFrameLatency = 1`), cached runtime `WINEMSYNC` capability detection, `!debug` hot-path bypasses in `opengl-wrapper`, and `DXVK-macOS 1.10.3` for Direct2D SVG rasterization (`DXMT v0.80` lacks `IDXGISurface1` needed by `d2d1.dll`; `Wine Staging 11.18` remains the active runtime).

## Development Log

The following sections document how we got here (experiments, measurements, discarded approaches).

### OpenGL Experiments with Mesa

- Mesa for Windows 26.2.4 ([pal1000/mesa-dist-win](https://github.com/pal1000/mesa-dist-win), x64 release-msvc)
  is in `runtime/mesa/`. The build includes llvmpipe and Zink and supports `MESA_GL_VERSION_OVERRIDE`,
  `MESA_GLSL_VERSION_OVERRIDE`, `MESA_SHADER_CAPTURE_PATH`, `ZINK_DEBUG`.
- `mesa-test.sh llvmpipe|zink|aus|stopp` places `opengl32.dll` + `libgallium_wgl.dll` only next to `Edge.exe`
  (override `AppDefaults\Edge.exe\DllOverrides opengl32=native,builtin`), opens the part template directly,
  enables `GALLIUM_HUD=fps,cpu`, and captures all shaders (`C:\shaders\*.shader_test`) — followed by analysis
  of GLSL versions and whether geometry/tessellation shaders occur.
- **llvmpipe, Run 1 (2026-11-01):** Mesa's `opengl32` loads, but Solid Edge never has a context:
  `logs/mesa-llvmpipe.log` only contains `Mesa: error: GL User Error: glDisable/glMaterialfv/glColorMask/
  glDebugMessageInsert … called without a rendering context`, 0 captured shaders.
  Suspected cause: Wine's `gdi32.SetPixelFormat` forwards every call directly to the loaded `opengl32` (Mesa).
  Mesa's `DrvSetPixelFormat` rejects a second call on the same window (only returns TRUE for pbuffers,
  otherwise FALSE — in disassembly: `cmpl $0x1,%ebx; sete %sil`), whereas Windows and Wine's own OpenGL
  accept it for the same format (cf. [prospero-win PR #731](https://github.com/mpereiraesaa/prospero-win/pull/731)).
  Prepared: `patches/patch-mesa-setpixelformat.py` (always returns TRUE there), enabled via `MESA_PATCH=1`;
  proof run with `TRACE=1` (relay trace of gdi32 pixel format calls).
- **Trace result:** The hypothesis was wrong — the SetPixelFormat patch changes nothing. The **main viewport renders
  with llvmpipe** (axis triad and background visible). The errors come from secondary contexts:
  `gdi32.ChoosePixelFormat(…) retval=0` → `SetPixelFormat(…,0,…) retval=0`, caller `Visual.dll+0x90b4a`.
  Disassembly of this function: Solid Edge checks `GetObjectType(hdc) == OBJ_MEMDC` and requests for **memory DCs
  (offscreen bitmaps)** `dwFlags = 0x68` (`PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT`), and for
  windows `0x425` (`DOUBLEBUFFER | DRAW_TO_WINDOW | SUPPORT_OPENGL | SWAP_COPY`). Wish list: 32-bit color,
  accum 64/48, depth 24, stencil 8/0, 2 aux buffers; Solid Edge searches the first 256 formats itself and falls
  back to ChoosePixelFormat otherwise. Mesa's WGL can only draw to windows (and pbuffers), **no
  `PFD_DRAW_TO_BITMAP`** — on Windows only Microsoft's GDI software OpenGL provides that. A byte patch to the chooser
  therefore does not help (Mesa would need a window for it). Consequence: offscreen images (presumably thumbnails,
  possibly printing/SaveAsImage) are missing; the 3D working viewport is unaffected.
- Shader capture remained empty — in an empty part, Solid Edge apparently draws without its own GLSL programs
  (axis triad/background). Test with geometry: `SE_TESTDATEI='C:\…\Training\block.par'`.

- **Zink (Mesa 23.1.9 + sampler name patch):** runs without errors, 3D area remains light gray. Log
  `logs/mesa-zink-mesa-23.1.9-p.log`: all three swapchains belong to Zink (followed by its pipeline warning),
  1512×816 → when docking PathFinder 1483×673, all on the same `WineMetalView` → no conflict with DXVK.
  Wine source (win32u/winemac, 10.18): A child window's Metal view is created **hidden** and only becomes visible in
  `client_surface_present` (on every `vkQueuePresentKHR`); its position is only recalculated when the
  GL window itself is moved or its **direct** parent (`update_children_window_state` only goes one
  level deep) — if a grandparent window moves (MDI document window maximized), the view stays at the old
  position (matches the “white rectangle in the middle” with Wine's own OpenGL).
  Next test: `WINEDEBUG_EXTRA=+fps,warn+vulkan,+macdrv` shows whether/how often Zink presents and how Wine
  positions the views.

- **Zink presents only 3–4×** (+fps), after which Solid Edge draws without `SwapBuffers` (“GDI/OpenGL Hybrid
  (Backing store)” mode, `JRDrawHybrid` in `render.dll`). `Visual.dll` reads the switches for this via
  `JRenderRegistryBOOL(name, default 0)` from `HKCU\<JGetCurrentUserPath>\Render` — but **only** if
  `JGetDebugBOOL("ENABLE_RENDER_REGISTRY")` is true (debug key `HKCU\Software\Siemens\Solid Edge\Version 226\DEBUG`,
  DWORD values as under `DEBUG\LOGGING\SYSTEM`). Known Render values (all default 0): `UseSwapBuffers`,
  `UseHybridSwapBuffers`, `UseSingleSwapLayerBuffers`, `UseSeperateSwapLayerBuffers`, `ENABLE_TRIAD_CACHE`,
  `ENABLE_COLOR_LOGIC_OP`, `TraceBufferLogic`, `DisplayExtensionWarnings`.
  Test: `ENABLE_RENDER_REGISTRY=1` + `Render\UseHybridSwapBuffers=1` (+ `UseSwapBuffers=1`).

- **Gray block over everything (Zink ≥ 22.1):** Zink presents via Kopper → Vulkan swapchain → Metal view of the
  Mac driver, which sits above all Win32 content (ignores clipping/Z-order) and shows the last frame;
  Solid Edge subsequently draws via GDI / without SwapBuffers.
  Source finding: `wgl_require_gdi_compat` (Mesa 26.x only) filters **only pixel formats** for `PFD_SUPPORT_GDI`,
  while Zink's output path remains Kopper (`stw_st.c`: `resource_create_drawable`, `zink_flush_frontbuffer` →
  `zink_kopper_present_queue`) — so it does not help. `nullDescriptor` is mandatory starting with Mesa 25.2.
  **Mesa ≤ 22.0**, on the other hand: `wgl.c` creates Zink with the GDI software winsys (`zink_create_screen(winsys)`),
  `zink_flush_frontbuffer` reads back via `pipe_texture_map`, copies into the display target, and outputs it with
  `displaytarget_display` via GDI — GPU rendering, GDI output, no Vulkan window surface / Metal view.
  Kopper arrived in 22.1. 22.0 also has built-in MoltenVK support (`zink_internal_setup_moltenvk`) and no
  nullDescriptor requirement. → `runtime/mesa-22.0.3/` (pal1000 22.0.3 msvc, also includes `test_wgl.exe`).
  In 22.0.3, the `"sampler"` string is in the GLSL base-type name list (not in the NIR mode list as in 23.1) —
  test without patch first.

**KosmicKrisp** (LunarG, Vulkan driver directly on Metal, in Mesa): Vulkan 1.4 compliant, requires macOS 26
(Metal 4) and Apple Silicon. Tessellation is built in, **geometry shaders are not reported as
complete (as of Nov 2026)** — only on the roadmap. Catch for us: Wine runs on Mac as x86_64 under Rosetta, so its
Vulkan bridge can only load an x86_64 driver library; KosmicKrisp is only available prebuilt for arm64
(LunarG SDK, MacPorts `mesa +kosmickrisp`). An x86_64 build would have to be compiled ourselves and is completely untested.

### Offscreen OpenGL (View Cube, SaveAsImage, Thumbnails): `opengl-wrapper/`

Solid Edge renders these via OpenGL into **memory DCs** (`PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL |
PFD_GENERIC_FORMAT`, format selection in `Visual.dll+0x90b4a`); the `SetPixelFormat` callers are in `Visual.dll` at
`+0xe2b83` (`GTriad` code, cube/axis triad), `+0x3c26d6` (`JRC::CreateContext`, offscreen render context), and
`+0x5379d9` (dedicated thread). Mesa's WGL only supports windows/pbuffers → ChoosePixelFormat 0, SetPixelFormat(…, 0) FALSE.
`opengl-wrapper/memdc_gl.c` is a custom `opengl32.dll` in front of Mesa (Mesa's `opengl32.dll` renamed to `mesaogl32.dll`
next to it, 367 exports forwarded, 12 intercepted). For memory DCs: window format instead of bitmap format,
context on a hidden helper window of bitmap size, readback via `glReadPixels` into the DIB section
(or `SetDIBitsToDevice` for DDB/other formats) on `glFlush`, `glFinish`, `SwapBuffers`, context switch, and
deletion. Build: `opengl-wrapper/build.sh` (mingw-w64), test without Solid Edge: `opengl-wrapper/tests/run-memdc-test.sh`.
Logging: `MEMDC_GL_DEBUG=1`.

**Wrapper switches** (all via environment variables; with no variable set, no output and no intervention):

| Variable | Effect | Shipped |
|---|---|---|
| `MEMDC_GL_HUD_VIEW=fix` | **View cube & selection rectangle fix.** After `EnterCriticalSection`, `view.dvx` checks `CRITICAL_SECTION.LockCount` for ≠ 0 (0xb50c/0xb84c). Windows since Vista has −2 when held, Wine has 0, so the 3D view is never registered in the views table (`0xb7e0`) and the HUD (cube, selection rectangle, HUD_REFRESH) is never attached. The fix replaces both `je` instructions with NOPs (bytes verified beforehand) and retroactively registers already-created views once (`0xb7e0(this,1)`). Details: `docs/rechteck-und-wuerfel.md` §7.7 | **on** |
| `MEMDC_GL_OLEMENU=fix` | **“Close Sketch” fix.** Wine's `ole32!OleSetMenuDescriptor(NULL, …)` returns `E_FAIL` when no menu hook is installed for the thread anymore; Windows does not. When exiting the sketch/profile environment (in-place OLE), jengine calls `SetMenu(NULL)` twice; the second failure aborts `HProfiles::_EndSketch` and Solid Edge stays in sketch mode. The fix redirects jengine's import entry to a wrapper that turns `E_FAIL` into `S_OK` on removal. Details: `docs/skizze-schliessen.md` | **on** |
| `MEMDC_GL_EXIT` | **Exit fix**, active without variable (`0` disables). Solid Edge (render.dll, `JRC::~JRC` → `uglDeleteContext` → `wglMakeCurrent(NULL, NULL)`) only cleans up its OpenGL contexts in `DLL_PROCESS_DETACH`. By then `ExitProcess` has already terminated Mesa's threaded-context worker thread, so the flush waits forever. Once `RtlDllShutdownInProgress()` is true, the wrapper forwards nothing more to Mesa: wgl calls report success, and the thread's GL dispatch table is set to Mesa's no-op table (FLS callback at the start of `LdrShutdownProcess`). Details: `docs/beenden-haenger.md` | **on** |
| `MEMDC_GL_HUD_VIEW=1` | Diagnostics only: log JView fields per message (requires `MEMDC_GL_DEBUG`) | off |
| `MEMDC_GL_FRONT_FLUSH=1` | `glFlush` after drawing/copying to FRONT and when leaving FRONT. According to the code, unnecessary: all output to FRONT goes through `Visual!uglCopyBuffer` (0x38a800, sole `glCopyPixels` caller), which then calls `JFinish` → `glFinish` (0x38aa29) | off (after A/B test) |
| `MEMDC_GL_HUD_BRL=log\|force` | Diagnostics: replace `Visual!JGetBufferRegionLevel` with a reimplementation and log (`force`: at least 2 for view.dvx) | off |
| `MEMDC_GL_DEBUG=1` | Log to stderr, including `Activity/s` time series, callers (module+RVA), HUDCamera count, and blit log | off |
| `MEMDC_GL_DUMP_RENDERERS=<s>` | Call `render.dll!g_DumpRenderers()` every s seconds | off |
| `MEMDC_GL_VENDOR` / `MEMDC_GL_RENDERER` | Spoof `glGetString` (no effect on Solid Edge) | off |

**View cube labels (`wglUseFontOutlinesA/W`, `opengl-wrapper/font_outlines.c`):**
- Mesa's `wglUseFontOutlinesW` is just a stub (`xor eax,eax; ret`). However, Visual creates the view cube's labels
  using it: Visual 0x1f590d, via `GLcontext::wglUseFontOutlinesW`, which calls the opengl32 import;
  per character `count` 1, `WGL_FONT_POLYGONS`, GLYPHMETRICSFLOAT per character. On failure the display list stays 0 and the
  cube has no text.
- The wrapper implements both functions itself, **based on Wine's `dlls/opengl32/wgl.c`
  (`wglUseFontOutlines_common`; © 1999 Lionel Ulmer, 2005 Raphael Junqueira; LGPL 2.1+)**:
  - `GetGlyphOutline(GGO_NATIVE)` with identity matrix at font size 1024 (em);
  - quadratic splines via Bézier subdivision down to `deviation` (≤ 0 → 1/1024);
  - one display list per character with `glFrontFace(GL_CCW)` and trailing `glTranslated` by the advance width.
  - `WGL_FONT_POLYGONS` is tessellated **without glu32**. Wine's glu32 tessellator tessellates concave contours incorrectly: “E”,
    “F”, “W” turned into single triangles, confirmed in the memdc test with ~50% overlap regardless of COMBINE and winding rule.
    Instead, a trapezoid tessellation using TrueType's nonzero rule is used:
    - horizontal bands between all vertex and intersection y-coordinates;
    - intersected edges sorted by x and paired by winding number;
    - two counter-clockwise `GL_TRIANGLES` per span.

    This handles holes (O, B, R, A), concave, and overlapping contours. A native cross-check against a
    point-in-polygon reference (E, F, W, O with hole, overlapping rectangles) showed zero discrepancies; only for W
    were 10 pixels exactly on edges.
  - `WGL_FONT_LINES` draws `GL_LINE_LOOP`s.
  - `extrusion` is ignored as in Wine (flat glyphs); only `TT_PRIM_LINE` and `TT_PRIM_QSPLINE` are supported.
- Test: `opengl-wrapper/tests/run-memdc-test.sh` draws 'W' as filled polygons and as outlines into the memory DC and checks
  the pixels. It also compares E, W, F, H, B, O, R, and A (Arial and Tahoma, regular and bold) by overlap against
  GDI `TextOut`; intersection/union ≥ 75% is required. In the “mesa-only” cross-check, the font tests fail as expected
  because Mesa only has a stub there.

**Buffer Regions** (`opengl-wrapper/bufregion.c`): Solid Edge backs up the rendered background using
`GL_KTX_buffer_region` (queries `glDrawBufferRegion[ARB|EXT]` via `wglGetProcAddress`, does not check any
extension string) and draws dynamic overlays (pre-highlighting, view cube) on top. Mesa lacks this →
overlays are missing. The wrapper provides `glBufferRegionEnabled/NewBufferRegion/DeleteBufferRegion/
ReadBufferRegion/DrawBufferRegion` and `wglCreate/Delete/Save/RestoreBufferRegion` (each also with ARB/EXT)
and appends `GL_KTX_buffer_region` and `WGL_ARB_buffer_region` to the extension strings. GPU implementation:
one window-sized FBO per region (RGBA8 and DEPTH24_STENCIL8), save/restore via `glBlitFramebuffer` in window
coordinates; scissor, write masks, rasterizer discard, sRGB, FBO/renderbuffer bindings, and read/draw buffers
are saved and restored.
Subsequent finding: Solid Edge resolves the KTX functions via lazy-binding thunks (fallback: empty stub) and only
queries `glDrawBufferRegion` as an availability check; `JRC::SaveBufferRegion/RestoreBufferRegion` are stubs
(`E_NOTIMPL`). Whether buffer regions are used is decided by `JGetBufferRegionLevel(features)`: level 2 when feature
bit 16 (`JRENDER_HARDWARE_BACKINGSTORE`) and `DEBUG\ENABLE_BUFFER_REGIONS` (default 1) are set. The renderer features
depend on vendor detection: `glGetString(GL_VENDOR)` is checked against NVIDIA/ATI/AMD/INTEL/VMWARE/MICROSOFT,
and another string (presumably `GL_RENDERER`) additionally against QUADRO/GEFORCE/RADEON … — Mesa (“Collabora Ltd”,
“Mesa/X.org”) is unknown. Test: `MEMDC_GL_VENDOR` / `MEMDC_GL_RENDERER` spoof the strings (default: off).
Result: spoofing changes nothing — bit 16 does not depend on the vendor. Verified chain (static):
- `render.dll!JRenderManager::CIJRenderSetupImp::InitializeRenderer` (RVA 0x193460–0x193ff4, arguments hWnd, hDC,
  `dwFeatureHints`) computes the features from the **caller's hints**: hints 0 → 0x1000017 (GDI branch), 0x20 →
  0x100D027 etc.; bit 16 of the hints is cleared (`btrl $0x10` at 0x193567), unless bit 25/26 are set.
- Bit 16 is only set in the OpenGL branch (hints & 0x20): at 0x19382e–0x193877 `|= 0x1011000`, if
  `GetObjectType(hDC)` ∉ {4 METADC, 12 ENHMETADC}, `Visual.dll!SupportsOpenGL(hDC, features)` is TRUE (pixel format
  present and writable), and hWnd ≠ 0 — and only if none of the special cases trigger beforehand
  ((features & 0xC000) = 0xC000, bit 14, (features & 0x1080000) = 0x1080000). Other set sites: 0x1938d3
  (`|= 0x80010000` when bit 31 without bit 26), 0x19390c (hints 0x2000022 → 0x82010022), 0x193b01 (`|= 0x80010020`).
- `JRC::ChoosePixelFormat` only copies the features (`JRC+0x3c`), `JAutoConfigureRendererFeatures` only modifies
  bits 13–15 and 24; `JGetBufferRegionLevel(features)` requires bit 16.
- Runtime evidence: `MEMDC_GL_DUMP_RENDERERS=<s>` calls `render.dll!g_DumpRenderers()` every s seconds; the
  output (`Primary=…,HWND=[…],Features=[…],Type=[…]`) appears in the log with `WINEDEBUG=+debugstr`.
- Regions: `Visual.dll` selects the method at 0x20e350 (`glRegionMode`, from `GLcontext::glCreateRegion`):
  `glBlitFramebuffer` present → **method 3 (FBO blit)**, else KTX (1), else `wglCreateBufferRegionARB` (2),
  else 5. Mesa has `glBlitFramebuffer` → KTX/WGL buffer regions are never needed.
- Hover run (blit log): on hover, Solid Edge restores depth and color via blit FBO → BACK,
  draws, saves BACK → FBO, and switches to the front buffer with `glDrawBuffer(GL_FRONT)`; `SwapBuffers` is
  never called. Mesa 22.0.3 only flushes the front buffer in `glFlush`/`glFinish` (`st_manager_flush_frontbuffer`,
  only if the FRONT renderbuffer is `defined` since the last flush → `stw_st_framebuffer_flush_front` →
  `zink_flush_frontbuffer` → GDI). `MEMDC_GL_FRONT_FLUSH=1` triggers this exact path whenever FRONT is
  blitted/copied/drawn to or exited; the log shows whether Solid Edge calls `glFlush`/`glFinish` itself during the
  FRONT phase.
- Selection rectangle (rubber-band): `render.dll` (function 0x1af520) selects the buffer type; `DISABLE_FAST_RUBBERBAND`
  (debug BOOL, default **1**) maps fast types 3/4 to slow types 1/2, `FORCE_FAST_RUBBERBAND`
  (default 0) does the reverse. Candidates for drawing: GDI XOR (`SetROP2` + `Polyline`/`Rectangle`/`LineTo` are imported in
  render.dll/Visual.dll), GL XOR (`glLogicOp` in Visual.dll/igl.dll), `JRDrawHybrid::rdraw_BeginXORHilite`
  /`rdraw_DrawLineStringGhost`. Measurement: wrapper logs `glLogicOp`/`GL_COLOR_LOGIC_OP`, relay on
  gdi32/user32 drawing functions.
  Measurement run 1: no GDI XOR, no logicOp during drag; at that time the wrapper only logged the first N
  calls per function — so GL activity was not ruled out. Since then: `Activity/s:` time series (flush,
  finish, swap, blit, drawbuf FRONT/BACK, logicop, copypixels, glBegin lines/polys/points, ops in FRONT).
  Load phase: Zink's GDI output = `StretchDIBits`; `render.dll+0x575fc` (`SetROP2(R2_COPYPEN)`) belongs to a
  mode reset (`glLogicOp(GL_COPY)` + `glDisable(GL_COLOR_LOGIC_OP)` + `SetROP2`), so it is **not** a
  GDI overlay.
  Static analysis (`docs/rechteck-und-wuerfel.md`): In Part mode, the select command
  (`partDcx!JMSmartLocateCmd`) draws the rectangle as a HUD transient via `IJRenderLite` (render.dll). The view cube is
  `Visual!HUDCamera` (GL immediate mode). Both are overlay nodes (type 0x4E, `GSCENE_ENUM_OVERLAY`).
  `JRubberBand`/`FAST_RUBBERBAND` belong to the 2D environments.
- Hover: `render.dll` reads `HiliteAsWireframe` (BOOL) and `HiliteRenderMode` (DWORD, defaults 1 and 3) via
  `JRenderRegistryBOOL/DWORD` — only effective with `DEBUG\ENABLE_RENDER_REGISTRY`.

### Ribbon Icons with SVG d2d1 (nanosvg) – Remaining Issues

- Source of icons: `Program/Images/Ribbon/Dark/*_<ID>.svg` (437 files); the ID is the command/string ID from
  `ResDLLs/0007/Ribbon.drx` (e.g., 125 “Dimension” → `GRP-GROUP-DIMENSION_125.svg`, 126 “Pattern”). Plus ~1000
  SVG resources (type `SVG`) in the `.drx` files for dialogs/image lists.
- nanosvg test (`clang` + header from solid-edge-wine-fixes, same parameters as the d2d1 patch): all 437 parse,
  no empty results. Unsupported features: `clip-path` 40× (only rounded corners missing — converting
  “clip shape instead of fill” degrades these icons, so not enabled by default), `<text>` 3×, `mask` 2×; in the
  resources additionally `<image>` 11×, `filter` 3×, `<use>` 2×. `patches/svg-vereinfachen.py` (style→inline,
  resolve `<use>`, clip only with `--clip`) modifies 0 files in the ribbon and 2 in resources.
- “Dimension” (125) renders completely with nanosvg at 64/32/24/16 px → not an SVG problem; presumably disabled
  state (dimension commands only active in sketches) or its disabled rendering.
- “Part Configurations” (647) has **no** file in `Images/Ribbon` and no SVG resource with this ID —
  the icon comes from another source (runtime trace needed).

### Graphics: Why DXVK + Patch

Solid Edge draws parts of the UI with Direct2D. Wine's Direct2D always requires a **Direct3D 10** device
(`D3D10CreateDevice1`, feature level 10_0). Wine's own Direct3D (wined3d) only reaches 9_3 on macOS
(OpenGL 4.1 without `ARB_polygon_offset_clamp`; MoltenVK without geometry shaders). DXVK provides 10/11.
With DXVK 1.10.3, however, there was a use-after-free: `d2d_wic_render_target_Release` first releases the D2D context
(and thus the last device object), then the DXGI surface; DXVK 1.10 does not keep the device alive through the
surface. `patches/patch-d2d1.py` swaps the two releases in a copy of `d2d1.dll`, placed as a
native DLL in `system32` (DLL overrides `d3d10core,d3d11,dxgi,d2d1=native` in the registry).

**Since 2026-11-02: custom d2d1 build** (`d2d1-build/build.sh --install`, Wine 11.21 + SVG + Patch 0002). Codejock creates
a new D2D factory per SVG icon, Wine's d2d1 creates one D3D device per factory, and DXVK 1.10.3 never releases these devices
(reference cycle via `SwapDeviceContextState`). The result was 204 devices, 2,058 threads, and a 48 GB footprint. Now there is
one shared device per thread: 29 threads, 1.7 GB. The release order is in the source code, so `patch-d2d1.py` is
no longer needed for this. Details: `docs/threads-und-haenger.md`.

### Graphics Experiment Log

| Attempt | Result |
|---|---|
| wined3d OpenGL (default) | Feature level 9_3 → `d2d_factory_get_device Failed to create device` → crash in WIC (`BitmapClipper_Initialize` with null pointer) |
| `WINE_D3D_CONFIG=renderer=vulkan` | also 9_3 (MoltenVK without geometry shaders) → same crash |
| `csmt=0x0` | no change |
| GPU ID NVIDIA (`VideoPciVendorID/DeviceID`) | no change (limit comes from GL capabilities) – reverted |
| DXVK-macOS 1.10.3 (d3d11+d3d10core+dxgi native) | D2D gets a device; then use-after-free: read at `0xfeeefeeefeeefeee` in DXVK `d3d11.dll+0x135e40`, called from `d2d1.dll+0x4307d` (`d2d_wic_render_target_Release`) |
| `AppInit_DLLs=vulkan-1.dll` | no longer supported by Wine 11 |
| DXVK-macOS “repack” (with Wine's dxgi) | `d2d_factory_get_device … hr 0x887a0004` (DXGI_ERROR_UNSUPPORTED) |
| GPTK-Wine 7.7 + D3DMetal 3.0 | Splash appears (GDI), but D2D also fails (`hr 0x80004005`): D3DMetal only supports D3D11/12, Wine's d2d1 needs D3D10. Also license dialog “License directory not found” and on the cloned Wine 11 prefix dialog “rundll32.exe – This application could not be started” (prefix downgrade 11 → 7.7) |
| GPTK-Wine + DXVK | `Wine was built without Vulkan support` → does not work |
| **Wine 11 + DXVK + patched d2d1** | **works** – no crash, Solid Edge prompts for WebView2 |

### D3DMetal License

The file `D3DMetal.framework/Versions/A/Resources/LICENSE` in the Gcenx build only contains the BSD-2 notice for the
bundled xxHash library, no terms from Apple. Apple's own license for the Game Porting Toolkit is not
included in the Gcenx build (it belongs to the download on developer.apple.com); redistribution of D3DMetal is
therefore unclear. The DMG does not use D3DMetal.

### Performance, MSync & Metal 4 Findings (Phases 0–6)

Full benchmark methodology (`bench/run.sh`, `MEMDC_GL_PERF=1`), A/B results, and failure notes are recorded in [docs/performance-log.md](docs/performance-log.md):
- **2× Retina preserved as default:** Keeps `SE_RETINA_UI=1`, `SE_RETINA_VIEWPORT=1`, `SE_DPI=192`, `SE_PERF_PROFILE=quality`. On Mesa 22.0.3, lowering only `SE_RETINA_VIEWPORT=0` triggers Wine GDI CPU upscaling (`1×`→`2×`) in `StretchDIBits`.
- **MSync evaluation:** `Wine Staging 11.18` `ntdll.so` has no `WINEMSYNC` support (`WINEMSYNC=1` was previously a silent no-op). `env.sh`, `start.sh`, and `app/launcher.sh` now check and cache `ntdll.so` MSync capability. Tested prebuilt MSync engines (`WS12WineCX24.0.7_7`, `WS12WineSikarugir10.0_8`) run `wine cmd` with MSync, but `Edge.exe` fails COM registration on Wine 9.0 and page-faults on Wine 10.0.
- **Graphics translators:** `WineMetalGL 4.1.0` remained slower (~`277 ms` vs Mesa ~`200–245 ms`) on a full 2× Retina window; `DXMT v0.80` still lacks `IDXGISurface1`; `KosmicKrisp` (`20261102`, Vulkan 1.4 over Metal 4) passes `run-memdc-test.sh zink` but `Edge.exe` crashes with a null-pointer page fault on startup.
- **Direct2D SVG cache & wrapper hot paths:** Added `!debug` fast paths in `opengl-wrapper/memdc_gl.c` and a process-wide 256-entry premultiplied BGRA SVG cache + shared `NSVGrasterizer` in `d2d1-build/patches/0003-d2d1-svg-raster-cache.patch`. (`MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS=1` was tested and explicitly reverted after breaking Zink offscreen `glReadPixels`.)
