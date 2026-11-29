# Solid Edge on macOS: Performance Plan (handoff for the implementing model)

> **Audience:** a coding model that will do the implementation. Follow the phases in order. Every change goes behind a
> switch (env var or `config.conf` key), gets measured before and after, and lands as its own commit.
> **Do not touch the existing compatibility fixes** (HUD/LockCount patch, OLE menu fix, exit guard, buffer regions,
> font outlines, shared D3D device). If a speed-up breaks one of them, the speed-up loses.

---

## 0. How the app works today and where the time goes

```mermaid
flowchart LR
  SE["Edge.exe (x64, Rosetta 2)"] --> W["Wine Staging 11.18 (x86_64)"]
  SE -->|"Ribbon / UI: Direct2D"| D2D["custom d2d1.dll (nanosvg SVG)"] --> DXVK["DXVK-macOS 1.10.3 (2023)"] --> MVK["MoltenVK 1.4.0"] --> MTL["Metal"]
  SE -->|"3D viewport: OpenGL 3.2 compat"| WRAP["opengl32 wrapper (memdc_gl.c)"] --> MESA["Mesa 22.0.3 Zink"] --> MVK
  MESA -->|"every present / front flush: full frame GPU to CPU readback"| GDI["StretchDIBits to GDI"] --> MAC["winemac window surface (CPU copy) to CALayer"]
  W -->|"every wait / event / mutex"| WS["wineserver round trip"]
```

### Findings, checked against the repo and the runtime on this Mac (M4 Pro, macOS 27.2.1)

| # | Finding | Evidence | Impact |
|---|---|---|---|
| F1 | **`WINEMSYNC=1` / `WINEESYNC=1` do nothing.** The Gcenx `wine-staging-11.18` build has no msync code. `ntdll.so` only contains the libc symbol `_msync` and no `WINEMSYNC` string, and `wineserver` has no Mach semaphore sync. | `grep -a -c WINEMSYNC …/x86_64-unix/ntdll.so` → `0` | Every `WaitForSingleObject`, event, mutex and message wait is a wineserver round trip. This is the most likely cause of clunky tool selection (ribbon, command switches, COM, many threads). |
| F2 | **The 3D viewport presents through the CPU.** Mesa 22.0.3 Zink uses the GDI software winsys: on each SwapBuffers *and on each front-buffer flush* (hover highlights draw to `GL_FRONT` and call `glFlush`), the whole frame is read back and passed to `StretchDIBits`. Wine's Mac driver then copies it again into its window surface. With `SE_RETINA_VIEWPORT=1` (the default) that is about 20 MB per frame for a 1500×900 pt viewport. | `install-opengl.sh` comments, README "OpenGL Experiments", `memdc_gl.c` `mesa_StretchDIBits` hook | Slow orbit/pan/zoom and slow hover feedback. |
| F3 | **DXVK async is installed but switched off.** The `dxvk-macOS-async` build only compiles pipelines asynchronously when `DXVK_ASYNC=1` (or `dxvk.enableAsync = True`) is set. Nothing in the repo sets it. | `grep -r DXVK_ASYNC` → no hits | Stutter the first time each ribbon tab, icon or dialog is drawn (pipeline compiles on the UI thread). |
| F4 | DXVK and MoltenVK log at default levels (MoltenVK `mvk-info` lines end up in `start.log`). | `mesa-test.sh` filters `mvk-info`; `logs/start.log` | Small but free to remove. |
| F5 | Hot GL entry points that the wrapper intercepts (`glBegin`, `glEnable`, `glDisable`, `glDrawBuffer`, `glLogicOp`, `glFlush`, `glFinish`) do bookkeeping on every call even with `MEMDC_GL_DEBUG=0`. Examples: `zusammenfassung()` calls `GetTickCount()` before it checks `debug`, and `getenv("MEMDC_GL_VSYNC")` runs on every `wglMakeCurrent`. | `memdc_gl.c` lines ~678, ~1015, ~1498 | Small per-call cost, but `glBegin` runs thousands of times per frame (immediate mode) under Rosetta. |
| F6 | Memory-DC contexts (view cube bitmap, thumbnails) call `copy_back()` (synchronous `glReadPixels`) on **every** `glFlush`, `glFinish`, `SwapBuffers`, context switch *and* delete, which is often redundant. | `memdc_gl.c` `glFlush`/`glFinish`/`wglMakeCurrent`/`wglDeleteContext` | GPU pipeline stalls during hover and view-cube interaction. |
| F7 | The Metal-native GL backend (`SE_GL_BACKEND=winemetalgl`, WineMetalGL 4.1.0, OpenGL to Metal directly, no CPU readback) is already integrated but measured slower (155.8 ms vs 98.7 ms per `View.Update`). That number comes from one COM call, not from interactive fps, and the wrapper's front-buffer emulation (`wmgl_present_or_flush` does a full `SwapBuffers` per FRONT flush) is a likely cause. | README config table, `memdc_gl.c` ~1578 | This is the route that scales at Retina. It deserves a profiling pass. |
| F8 | Metal 4 path: **KosmicKrisp** (LunarG/Mesa Vulkan 1.4 driver on Metal 4) can replace MoltenVK. Wine loads the Vulkan *loader* (`libvulkan.1.dylib` sits next to `libMoltenVK.dylib`), so the ICD can be swapped with `VK_DRIVER_FILES` without rebuilding Wine. | `win32u.so` references `libvulkan.1.dylib`; `icd.d/MoltenVK_icd.json` | Affects DXVK (UI) and Zink (viewport) together. It also provides `nullDescriptor`, which unblocks newer DXVK 2.x. Experimental. |
| F9 | Retina UI at 192 DPI makes D2D rasterize every SVG icon at 4× the pixels, and the d2d1 SVG path re-rasterizes with nanosvg on each draw (to be confirmed in patch 0001). | `config.conf`, `d2d1-build/` | Ribbon hover and tab switches cost more. |

---

## Ground rules for the implementing model

1. **Measure first (Phase 0).** No tuning step counts as done without before/after numbers in `docs/performance-log.md`.
2. **One change per commit.** Every new behavior is controlled by an env var with a safe default. Defaults change only after a measured win and a manual regression pass.
3. **Regression checklist** (run it manually after every phase, and write the results into the log):
   - Ribbon icons render; hovering highlights icons; context menus open.
   - Open `Training\block.par`. Orbit, pan and zoom with the mouse. The view cube shows its labels, the selection rectangle works, hover highlighting works, dimension values are visible.
   - Create a sketch, then **Close Sketch** (must leave sketch mode).
   - `View.SaveAsImage` still produces a non-blank image.
   - Quit Solid Edge: `Edge.exe` and the Dock icon go away within 10 s.
4. Keep the repo's language and style: bash with `set -euo pipefail`, German identifiers are fine (match the surrounding code), and English comments.
5. Never edit the `prefix/` used for daily work while experimenting with new runtimes. Clone it first: `cp -c -R prefix prefix-exp` (APFS clone, instant) and use `WINEPREFIX=$PWD/prefix-exp`.
6. **Keep Retina support enabled by default (`SE_RETINA_UI=1`, `SE_RETINA_VIEWPORT=1`, `SE_DPI=192`).** Do not downgrade the default UI or 3D viewport resolution to hit speed targets; optimize the full 2× Retina pipeline (WineMetalGL, msync, SVG raster cache, wrapper fast paths, KosmicKrisp) and keep any 1× viewport / lower-DPI modes strictly opt-in.

---

## Phase 0: Measurement harness (do this first, ~1 session)

### 0.1 Wrapper perf counters (`opengl-wrapper/memdc_gl.c`)
Add `MEMDC_GL_PERF=1` (read once in `DllMain`, `static int perf;`). With it on, print one line per second to stderr, independent of `debug`:
- number of `StretchDIBits` calls coming from `libgallium_wgl` and the total pixels blitted (this needs the IAT hook from `mesa_hooks_einrichten()` to be installed **whenever `perf` or `vp_scale_half` is set**. Today it returns early unless `vp_scale_half`, so add `|| perf`),
- time spent inside `orig_StretchDIBits` (use `QueryPerformanceCounter`),
- number of `copy_back()` calls, split by caller (`flush`, `finish`, `swap`, `makecurrent`, `delete`), and their total time,
- number of `wglSwapBuffers` calls (window vs memory DC), plus `glFlush`/`glFinish` counts.

Write a `perf_tick()` helper modeled on `zusammenfassung()`, but gated on `perf`. Keep the existing `TRACE` behavior unchanged.

### 0.2 In-process benchmark command (`mcp/bridge/sebridge.cs`)
Add a `case "bench":` that runs **inside one bridge call**, so the per-call COM/RPC overhead is paid only once:
```csharp
static object Bench(Dictionary<string, object> a) {
    dynamic view = App().ActiveWindow.View;
    int n = (int)D(a, "n", 36); double step = D(a, "winkel", 10);
    double lx, ly, lz, hx, hy, hz; view.GetModelRange(out lx, out ly, out lz, out hx, out hy, out hz);
    var t = new List<double>(); var sw = new System.Diagnostics.Stopwatch();
    for (int i = 0; i < n; i++) {
        sw.Restart();
        view.RotateCamera(step, (lx+hx)/2, (ly+hy)/2, (lz+hz)/2, 0.0, 0.0, 1.0);
        view.Update();
        t.Add(sw.Elapsed.TotalMilliseconds);
    }
    t.Sort();
    return new Dictionary<string, object> { {"n", n}, {"median_ms", t[n/2]}, {"p95_ms", t[(int)(n*0.95)]}, {"max_ms", t[n-1]} };
}
```
Expose it in `mcp/solidedge_mcp.py` as tool `bench` (copy the pattern of `t_ansicht`).

### 0.3 `bench/run.sh` (new)
A script that:
1. starts Solid Edge with a fixed document (`SE_TESTDATEI` pattern from `mesa-test.sh`, default `Training\block.par`), with `MEMDC_GL_PERF=1`,
2. waits for the main window (copy the `pgrep` loop from `mesa-test.sh`), then waits a further 20 s,
3. runs the `bench` tool 3× through `python3 mcp/solidedge_mcp.py` (or a small inline Python that imports `Bruecke`) and records the median of the medians,
4. measures **ribbon latency**: `capture_anfordern` from `mcp/solidedge_mcp.py` can post clicks. Click 10 ribbon tabs in a loop and time from the click post until a window capture differs from the previous one. If this is too fiddly, record the time per tab switch with a stopwatch over 10 switches and enter it by hand. A crude number is better than none,
5. appends a row to `docs/performance-log.md`: date, git hash, env diff, bench median/p95, StretchDIBits/s, MB/s blitted, ribbon ms.

**Acceptance:** two runs in a row on an unchanged config differ by less than 10 %. Record the baseline for both `SE_RETINA_VIEWPORT=1` and `0`, and for both `SE_GL_BACKEND=mesa` and `winemetalgl`.

---

## Phase 1: Cheap environment wins (no compiled code)

All variables go into **both** `env.sh` and `app/launcher.sh` (they duplicate each other; keep them in sync), using the `${VAR:-default}` pattern so users can override them.

### 1.1 DXVK (ribbon / UI stutter), F3 + F4
```bash
export DXVK_ASYNC="${DXVK_ASYNC:-1}"            # async pipeline compilation (the async build ignores it otherwise)
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-none}"
export DXVK_LOG_PATH="${DXVK_LOG_PATH:-none}"
export DXVK_CONFIG_FILE="${DXVK_CONFIG_FILE:-$SE_ROOT/dxvk.conf}"   # launcher: "$RES/dxvk.conf"
```
New file `dxvk.conf` (repo root; `build-dmg.sh` must copy it into `Contents/Resources`):
```ini
dxvk.enableAsync = True
dxgi.maxFrameLatency = 1
d3d11.maxFrameLatency = 1
```
Check that the DXVK state cache file (`Edge.dxvk-cache`, created next to `Edge.exe` by default) exists after a session. If not, set `DXVK_STATE_CACHE_PATH` to a writable Windows path inside the prefix.
**Measure:** ribbon latency for the first and the second visit to each tab.

### 1.2 MoltenVK logging and A/B flags, F4
Add a default `MVK_CONFIG_LOG_LEVEL=1` (errors only). Then A/B each of the following **one at a time** with the Phase 0 bench, and keep only measured wins:
- `MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=1`
- `MVK_CONFIG_USE_MTLHEAP=1`
- `MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS=1` (lower latency for small submissions; may cost CPU)
- `MVK_CONFIG_MAX_ACTIVE_METAL_COMMAND_BUFFERS_PER_QUEUE=64`

### 1.3 Mesa (viewport) A/B
- `mesa_glthread=true`: offloads GL calls to a worker thread and helps CPU-bound immediate-mode rendering under Rosetta. **Mandatory check:** the quit test (exit hang, see `docs/beenden-haenger.md`). The wrapper's exit guard should cover it, but verify.
- `GALLIUM_THREAD` (leave the default on; only confirm it is not forced off anywhere).
- Make sure no debug variable leaks into normal launches: `MESA_DEBUG`, `GALLIUM_HUD` and `MESA_SHADER_CAPTURE_PATH` must only ever be set in `mesa-test.sh`.

### 1.4 Windows-side UI snappiness (registry, in `install.sh` and `apply-config.sh`)
In `apply-config.sh`'s generated `.reg` (bump `STATE` so it re-applies):
```
[HKEY_CURRENT_USER\Control Panel\Desktop]
"MenuShowDelay"="0"
"DragFullWindows"="0"
"UserPreferencesMask"=hex:90,12,03,80,10,00,00,00   ; menu/combobox/listbox/tooltip animations off
```
(Verify the mask against Wine's defaults: read the current value first with `wine reg query`, then clear only the animation bits: menu animation 0x02, combo 0x04, list smooth scroll 0x08, tooltip animation 0x0800, menu fade 0x0200.)

### 1.5 Solid Edge's own graphics options (discover, don't guess)
1. `wine regedit /E before.reg "HKEY_CURRENT_USER\Software\Siemens\Solid Edge\Version 226"`.
2. In Solid Edge, under Options → View/Display, turn off: view transition animation (smooth view changes), anti-aliasing / multisampling, and "dynamic display / show silhouettes during view manipulation" if present.
3. Export again as `after.reg` and `diff` the two files.
4. Add the changed values to `set-standard.sh` **only when `SE_PERF_PROFILE=fast`** (see 1.6). Defaults stay factory as the README promises.

### 1.6 One user-facing knob: `SE_PERF_PROFILE` in `config.conf`
```
# quality  = shipped default: full 2x Retina UI + 2x Retina 3D viewport (192 DPI)
# balanced = opt-in: SE_RETINA_VIEWPORT=0 (viewport at 1x, UI stays 2x Retina)
# fast     = opt-in: balanced + SE_DPI=144 + Solid Edge view options from 1.5
SE_PERF_PROFILE=quality
```
Resolve it in `env.sh`/`launcher.sh` **before** the individual `SE_*` defaults, so explicit `SE_*` values still win. Document it in the README configuration table. Also add `SE_PERF_PROFILE` to the `_OVR_*` override-preservation lists in both files.

### 1.7 macOS: keep the app from being throttled
In `app/Wine-Info.plist` (the bundle that the Dock shows as "Solid Edge 2026"), add:
```xml
<key>NSAppSleepDisabled</key><true/>
<key>LSApplicationCategoryType</key><string>public.app-category.graphics-design</string>
```
`NSAppSleepDisabled` prevents App Nap from coalescing timers when the window is partly covered. Check `app/wine-umbenennen.sh` to confirm this plist is the one actually used.

**Phase 1 acceptance:** ribbon second-visit latency and bench median both improve, or the flag is reverted. Fill in the log table.

---

## Phase 2: Real msync, F1 (biggest expected win for "clunky")

Goal: a Wine runtime whose `ntdll.so` really implements msync (Mach-semaphore sync). Work in `prefix-exp`.

### 2.1 Add a runtime slot instead of replacing the current one
In `env.sh`, add `SE_RUNTIME=msync` next to `staging`/`gptk`:
```bash
  msync)
    WINE_BIN="$SE_ROOT/runtime/Wine Msync.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix-exp}"
    ;;
```

### 2.2 Candidates, in order
For each candidate, run this **detection check** before anything else:
```bash
LC_ALL=C grep -a -c WINEMSYNC "<wine>/lib/wine/x86_64-unix/ntdll.so"   # must be > 0
```
and at runtime, `WINEMSYNC=1 wine cmd /c exit`. msync builds print a line such as `msync: up and running.` to stderr.

1. **Gcenx "wine-crossover"/WineCX builds** (CrossOver open-source tree, which contains msync). Use the newest one that is ≥ Wine 10 base. Check whether DXVK-macOS and the custom `d2d1.dll`/opengl wrapper still load.
2. **Sikarugir engines** (successor of Kegworks/Wineskin) with msync. The README notes that `WS11WineSikarugir11.0_1` failed to start child processes on macOS 27.2. Try the newest engine (WS12…) before giving up.
3. **Build Wine 11.18-staging + msync yourself** (marzent's `wine-msync` patch set, as rebased in CrossOver/WineCX). Only do this if 1 and 2 fail. It is a large job. Write down the build steps in `docs/msync-build.md` and stop to ask the user before investing in it.

### 2.3 Validation per candidate
Prefix compatibility (a prefix created by Wine 11 may complain on an older Wine). Then the full regression checklist plus the Phase 0 bench and ribbon latency. Also check thread and memory behavior with `ps -M` like in `docs/threads-und-haenger.md`.

### 2.4 Housekeeping regardless of the outcome
- In `env.sh` and `launcher.sh`, replace the comment "Faster synchronization via Mach semaphores" with an honest one, and set `WINEMSYNC`/`WINEESYNC` only when the runtime supports it (use the grep detection, cached in a stamp file).
- Log the result once at launch (`echo "msync: active|unavailable" >> start.log`).

**Acceptance:** with a working msync runtime, ribbon latency improves by ≥ 20 % with no regressions. Then make `msync` the default runtime: update `setup.sh` (`WINE_URL`) and `build-dmg.sh`.

---

## Phase 3: Wrapper hot-path cleanup (`opengl-wrapper/memdc_gl.c`), F5/F6

Small, safe C changes. Rebuild with `opengl-wrapper/build.sh`, and run `opengl-wrapper/tests/run-memdc-test.sh` after each one.

### 3.1 Zero-cost fast paths when not debugging
- `zusammenfassung()`: move `if (!debug) return;` **before** `GetTickCount()`.
- `glBegin`, `glEnable`, `glDisable`, `glLogicOp`, `glDrawBuffer`, `glCopyPixels`, `glDrawPixels`: add a top-of-function fast path:
  ```c
  if (!debug && !is_wmgl && !front_flush_an_cached) { r_glBegin(mode); return; }
  ```
  Careful: `glDrawBuffer` **must** still update `zeichenpuffer_aktuell` (it is used by `wmgl_present_or_flush` and `nach_front_operation`), and `glCopyPixels` must still apply the half-res scaling when `vp_scale_half`. Write each fast path so that only the counters, `aufrufer()` and logging are skipped.
- Cache `front_flush_an()` and the `MEMDC_GL_VSYNC` getenv in `DllMain` (static ints), instead of calling them on each call / each `wglMakeCurrent`.
- `wglMakeCurrent`: the five `*_einrichten()` calls each return early through a static flag. Combine them behind one `static LONG alle_hooks_fertig;` that is set once all five have succeeded. This saves five calls per make-current.

### 3.2 Avoid redundant memory-DC readbacks (gated on Phase 0 counters)
Only if `MEMDC_GL_PERF` shows more than one `copy_back` per frame for the same memory DC:
- Add `BOOL dirty;` to `struct memdc`. Set `dirty = TRUE` in `wglMakeCurrent` when a memory DC becomes current, and in every intercepted draw entry (`glBegin`, `glCallList(s)`, `glDrawPixels`, `glCopyPixels`, `wglUseFontOutlines*` paths). Also intercept `glClear`, `glDrawArrays` and `glDrawElements` only for the memdc case: add them to `ABGEFANGEN` in `gen-def.py` and forward directly when `current_md()==NULL`.
- In `copy_back()`: `if (!md->dirty) return; … md->dirty = FALSE;`.
- Keep `copy_back` unconditional in `wglDeleteContext` and in `wglSwapBuffers` (correctness first).
- Behind `MEMDC_GL_LAZY_COPY=1` until verified. Test: view cube labels, `SaveAsImage`, thumbnails in the file-open dialog.

### 3.3 `glFinish` on window DCs
`SE_FAST_FINISH=1` already maps it to `glFlush`. Leave it as is.

**Acceptance:** bench median not worse, and the CPU % of Edge.exe during orbit is lower (`top -pid`).

---

## Phase 4: Viewport present path (F2, F7). Pick the winner by measurement

### 4.1 Make WineMetalGL competitive (no CPU readback; uses Metal directly)
With `SE_GL_BACKEND=winemetalgl` + `MEMDC_GL_PERF=1`, run the bench and record presents per frame:
1. If `wmgl_present_or_flush` issues more than one `r_SwapBuffers` per Solid Edge frame, coalesce: only present on FRONT flush when `front_schmutzig` is set **and** at least 4 ms have passed since the last present. Otherwise just `r_glFlush()` and leave `front_schmutzig` set, so the next flush or swap presents. Put this behind `MEMDC_GL_WMGL_COALESCE=1`.
2. Confirm that vsync is really off (`r_SwapIntervalEXT(0)` is called; log it once).
3. Read `runtime/winemetalgl-4.1.0/.../docs/performance.md` and `README.md` for documented runtime switches (e.g. `WINEMETALGL_*`), and A/B any that relate to present mode, command buffer batching or shader caches.
4. Check for a newer WineMetalGL release (≥ 4.1.0). The project ships often, and `install-winemetalgl.sh` pins the version.
5. If WineMetalGL then beats Mesa in **interactive** bench at `SE_RETINA_VIEWPORT=1`, propose switching the default for the `quality` profile.

### 4.2 Cheaper GDI present for Mesa (experimental, behind a flag)
In `mesa_StretchDIBits` (already IAT-hooked):
- **Skip identical presents:** Mesa's front-buffer flush can blit unchanged frames. Keep a 64-bit hash of a sparse sample (e.g. every 97th pixel) of `lpBits` per HWND. If the hash, size and destination match the previous call, return `DestHeight` without calling GDI. Flag: `MEMDC_GL_SKIP_DUP=1`. Measure the hit rate with `MEMDC_GL_PERF` first; if it is below 10 %, drop the idea.
- Do **not** attempt dirty-rectangle clipping. Solid Edge draws overlays outside any rectangle the wrapper can see, which would corrupt the image.

### 4.3 Keep Retina viewport as the default
Keep `SE_RETINA_VIEWPORT=1` (`quality` profile) as the shipped default so 2× Retina sharpness is preserved in both the UI and 3D viewport. Use Phase 0 numbers for `SE_RETINA_VIEWPORT=0` only as a reference for the opt-in `balanced` profile, and rely on Phase 4.1 (WineMetalGL coalescing/tuning) or Phase 6 (KosmicKrisp) to make full 2× Retina fast by default.

---

## Phase 5: Ribbon / Direct2D path (F9)

### 5.1 Measure D2D
Patch 0002 adds a `d2dstat` debug channel. Run with `WINEDEBUG_EXTRA=+d2dstat` (via `mesa-test.sh`) and count SVG draws and device/target creations per ribbon tab switch.

### 5.2 Cache rasterized SVG icons in `d2d1.dll` (new patch `d2d1-build/patches/0003-d2d1-svg-raster-cache.patch`)
1. Read `downloads/se-wine-fixes/0001-d2d1-implement-svg-documents-with-nanosvg.patch` (downloaded by `d2d1-build/build.sh`). Find where `DrawSvgDocument` rasterizes (`nsvgRasterize`) and uploads the result as a bitmap.
2. Add a per-device LRU cache (256 entries) keyed by `(svg document pointer, document generation counter, target pixel width, height, transform scale rounded to 1/64)`. The value is the uploaded `ID2D1Bitmap` (or the RGBA buffer, if bitmaps cannot outlive the target). Bump the document's generation counter in every mutating SVG method (`SetAttributeValue`, `SetViewportSize`, element insert/remove…) so stale entries can never hit.
3. Release the cache when the device or factory is destroyed (hook into the shared-device FLS cleanup from patch 0002).
4. Wire it into `d2d1-build/build.sh` after patch 0002, and add an env kill switch `D2D1_SVG_CACHE=0`.

**Measure:** ribbon latency and `d2dstat` raster counts before and after.

### 5.3 Newer D3D11 to Metal layer: DXMT (optional)
The README rejected DXMT v0.80 because it lacked `IDXGISurface1::GetDC`, which d2d1 needs. Newer DXMT work reportedly implements GDI-compatible surfaces (`GetDC`/`ReleaseDC`). Check the latest DXMT release notes for that. If present, try it in `prefix-exp`. DXMT needs its unix-side `winemetal.so` matched to the Wine version, so follow its install docs exactly. DXMT translates D3D11 straight to Metal (no Vulkan hop). Compare ribbon latency against DXVK + async.

---

## Phase 6: Metal 4 via KosmicKrisp (experimental, F8)

1. Get KosmicKrisp from the LunarG Vulkan SDK for macOS (or build it with Mesa `-Dvulkan-drivers=kosmickrisp`). **Wine here is x86_64 under Rosetta, so the dylib must contain an x86_64 slice.** Check with `lipo -info`. If it only ships arm64, build Mesa for x86_64 (meson cross file with `-arch x86_64`). If that fails, stop and report: the approach then needs an arm64 Wine (CrossOver 27 arm64 bottles or MetalSharp Wine+FEX, both mentioned in the WineMetalGL README), which is a separate project.
2. Point Wine's loader at it for a test run only:
   ```bash
   VK_DRIVER_FILES=/path/to/kosmickrisp_icd.x86_64.json ./mesa-test.sh zink
   ```
   Add `SE_VULKAN_ICD=moltenvk|kosmickrisp` to `env.sh`/`launcher.sh`, mapping to `VK_DRIVER_FILES` (unset = MoltenVK as today).
3. Verify that both DXVK (ribbon icons) and Zink (viewport) work, then run the bench.
4. Only if 3 passes: try upstream **DXVK 2.x** instead of DXVK-macOS 1.10.3 (KosmicKrisp provides the `nullDescriptor`/robustness2 features that DXVK 2 needs). Keep the d2d1 shared-device patch. Watch the thread count (`docs/threads-und-haenger.md`), because DXVK 2 has a different thread model.
5. Do **not** try a newer Mesa Zink for the viewport as part of this phase: Mesa ≥ 22.1 presents through a Vulkan swapchain (the gray-block-over-UI problem in the README) regardless of the ICD.

---

## Deliverables checklist

- [ ] `docs/performance-log.md` with baseline + one row per change
- [ ] `MEMDC_GL_PERF`, `bench` bridge command, `bench/run.sh`
- [ ] Phase 1 env/registry/plist changes, `dxvk.conf`, `SE_PERF_PROFILE`
- [ ] msync runtime evaluated; `WINEMSYNC` only set when real
- [ ] Wrapper fast paths (+ optional lazy copy-back)
- [ ] WineMetalGL coalescing experiment with numbers
- [ ] d2d1 SVG raster cache patch 0003
- [ ] (optional) DXMT and KosmicKrisp reports, with numbers or the exact blocker
- [ ] README configuration table + "Development Log" section updated

## Expected payoff (rough, to be confirmed by Phase 0)

| Change | Tool selection / UI | Viewport |
|---|---|---|
| Real msync (Phase 2) | **High** | Medium |
| DXVK async + logs off (1.1) | **High on first use**, low after | none |
| Menu delays/animations off (1.4) | Medium (perceived) | none |
| SVG raster cache (5.2) | Medium–High | none |
| Retina viewport off / profile (1.6, 4.3, opt-in only) | none | **High (≈4× fewer pixels)** |
| WineMetalGL tuning (4.1) | none | High at 2× Retina, if coalescing works |
| Wrapper fast paths (3.x) | low | Low–Medium |
| KosmicKrisp / DXVK 2 (6) | Medium | Medium (unknown) |
