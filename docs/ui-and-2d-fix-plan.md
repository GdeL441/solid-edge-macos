# Solid Edge 2026 on macOS — UI, 2D Performance & Visual Artifacts Fix Plan

> **Target Audience:** Implementing coding agent. Execute the phases **strictly in order (Phase 1 → Phase 7)**.
> Every root cause below has been verified against the codebase, Wine 11.21 (`winemac.drv` / `d2d1`), and runtime traces in `logs/start.log`. Follow the exact file paths, line numbers, invariants, and verification commands in each phase.

---

## 0. Mandatory Guardrails (Read Before Editing Any File)

1. **Never break existing compatibility fixes:**
   - `MEMDC_GL_HUD_VIEW=fix` (`view.dvx` `LockCount` NOP patch + retroactive `JView` registration in `opengl-wrapper/memdc_gl.c`).
   - `MEMDC_GL_OLEMENU=fix` (`jengine.dll` `OleSetMenuDescriptor` hook in `opengl-wrapper/memdc_gl.c` — needed for "Close Sketch").
   - `MEMDC_GL_EXIT` (`RtlDllShutdownInProgress` + FLS exit guard in `opengl-wrapper/memdc_gl.c`).
   - `opengl-wrapper/font_outlines.c` (`wglUseFontOutlinesA/W` trapezoid tessellator) and `opengl-wrapper/bufregion.c` (`GL_KTX_buffer_region` / `WGL_ARB_buffer_region`).
   - `d2d1.dll` export ordinals in `d2d1-build/build.sh` (**Solid Edge imports `D2D1CreateFactory` by ordinal 1** — never change `.spec` export ordering) and shared per-thread D3D10 device (`0002-d2d1-geteiltes-d3d-geraet.patch`).
2. **Keep 2× Retina enabled by default:**
   - Do **not** set `SE_RETINA_UI=0`, `SE_RETINA_VIEWPORT=0`, or lower `SE_DPI` below `192` as a "fix". All fixes must work cleanly at full 2× Retina (`SE_DPI=192`).
3. **Always bump `STATE` in `apply-config.sh`:**
   - `apply-config.sh` (lines 23–49) exits early if `$WINEPREFIX/.se-config-state` matches `STATE`. Whenever you edit registry keys, Gecko prefs, WebView2 policies, or DLL deployment in `apply-config.sh`, **increment the version token in `STATE` (line 23, e.g. `ui=snappy-v8` → `ui=snappy-v9`)** or `apply-config.sh` will silently do nothing!
4. **Always stop Solid Edge before rebuilding/installing DLLs or running `apply-config.sh`:**
   - `apply-config.sh` (line 30) also exits early if `Edge.exe` is running (`pgrep -qf 'Program[/\\]Edge\.exe'`). Always shut down Wine first:
     ```bash
     source ./env.sh && "$WINESERVER" -k || true
     ```
5. **Keep `env.sh` and `app/launcher.sh` in sync:**
   - Environment variables and runtime selection logic are duplicated in `env.sh` (CLI `./start.sh`) and `app/launcher.sh` (`Solid Edge 2026.app`). Update both whenever changing environment flags.
6. **Gate new C behaviors behind environment variables (default ON once verified, `=0` disables):**
   - Match the existing pattern in `DllMain` (`opengl-wrapper/memdc_gl.c` lines 4063–4088) and `d2d1-build/` (`D2D1_*` env vars) so any individual change can be A/B tested or disabled instantly without recompiling.
7. **Do not take screenshots automatically (token conservation):**
   - Do **not** invoke `secapture` or capture/inspect screenshots on your own during implementation or verification.
   - Rely on unit tests (`run-memdc-test.sh`), benchmarks (`bench/run.sh`), and diagnostic logs (`MEMDC_GL_DEBUG=1`, `MEMDC_GL_DEBUG_LAYERED=1`, `+d2dstat`).
   - Whenever visual verification or a screenshot is genuinely needed (e.g., checking tooltip scaling, radial menu/tool boxes, Discover overlay, or final UI), **pause execution and ask the user** to check visually or provide a screenshot.
8. **Standard build & unit-test commands:**
   - Rebuild `opengl32.dll` wrapper:
     ```bash
     ./opengl-wrapper/build.sh ./runtime/mesa-22.0.3
     ./opengl-wrapper/tests/run-memdc-test.sh
     ./apply-config.sh
     ```
   - Rebuild `d2d1.dll`:
     ```bash
     ./d2d1-build/build.sh --install
     ./apply-config.sh
     ```

---

## 1. Root-Cause Summary Map

```mermaid
flowchart TD
  S1["1. Tooltips & WebViews scaled wrong"] --> C1["Enhanced Tooltips use Wine Gecko (mshtml/xul.dll) with no layout.css.devPixelsPerPx;\nHomeScreen uses WebView2 (msedgewebview2.exe) without HIGHDPIAWARE or --force-device-scale-factor"]
  S2["2. UI flashes & Discover webpage stays overlaid"] --> C2["memdc_gl.c wmgl_cover_winevent fires on EVERY window move/show/hide (flashing MemDcGLCover),\nwhile wmgl_sync_remote_children misses 2D/startup (no gl_hwnd) and ignores Z-order occlusion over Discover WebView2"]
  S3["3. Black square around right-click Radial Menu\n& black boxes under tools"] --> C3["winemac.drv LWA_COLORKEY (CGImageCreateWithMask) renders masked pixels opaque black;\nmemdc_gl.c misses ToolkitPro2410vc170x64U.dll & XTPShadow, requires w==h & crKey==0, and calls SetWindowRgn(NULL) before every WM_PAINT"]
  S4["4. 2D drawing & putting measures insanely slow"] --> C4["2D Draft/Hybrid uses a 2966x1337 (16 MB) Memory DC:\nwglMakeCurrent uploads 16 MB via glDrawPixels(FRONT_AND_BACK), glFlush/glFinish read back 16 MB,\nand wglMakeCurrent(NULL) reads back 16 MB a SECOND time per primitive (~48 MB + 3 GPU stalls/event)"]
  S5["5. Dialog boxes & toolbars open slowly"] --> C5["Even on svg_cache hit, d2d1 WICBitmapRenderTarget creates ID2D1Device + 3 GPU textures,\ndraws a GPU quad, and stalls UI thread on synchronous ID3D10Texture2D_Map(READ) per icon"]
  S6["6. HomeScreen slow & ./start.sh lacks MSync"] --> C6["WebView2 runs with --disable-gpu AND --disable-software-rasterizer at 2x Retina;\nenv.sh defaults to Wine Staging (msync: unavailable) while launcher.sh uses MetalSharp-Wine"]
```

---

## Phase 1: Fix Tooltip & WebView2 DPI Scaling

### Why this happens (verified in `logs/start.log` & `apply-config.sh`)
Solid Edge uses **two different HTML engines**:
1. **Wine Gecko (`mshtml` / `xul.dll` 2.47.4)** renders Enhanced Tooltips (`ResDLLs/*/tooltips/*.html`), Command Finder (`CmdFinder.htm`), and `SE Mainframe Background.htm`. `apply-config.sh` (line 255) sets `"Edge.exe"="~ HIGHDPIAWARE"` at `SE_DPI=192` (`2.0×`), so Solid Edge sizes the tooltip HWND in 2× physical pixels, but `apply-config.sh` (lines 447–455) never sets `layout.css.devPixelsPerPx` in `se-video.js`. Gecko renders CSS `12px` text and `.mp4`/`.gif` media at the wrong scale inside the 2× container.
2. **Microsoft Edge WebView2 (`msedgewebview2.exe`)** renders `HTMLDLGS/StartPageNew.html` and `WelcomePage.html` (HomeScreen / Learn). `msedgewebview2.exe` runs as a separate child process **without** `"~ HIGHDPIAWARE"` in `AppCompatFlags\Layers` and without `--high-dpi-support=1 --force-device-scale-factor=<scale>` in `AdditionalBrowserArguments`, causing cross-process HWND DPI virtualization mismatches.

### Files to modify
- `apply-config.sh` (lines 23, 254–256, 447–455)
- `install-webview2.sh` (lines 11–25)

### Step-by-step instructions
1. **Compute scale factor in `apply-config.sh`:**
   - In the Python registry generator block of `apply-config.sh` (around line 180), compute:
     ```python
     scale_str = f"{dpi / 96.0:.2f}".rstrip("0").rstrip(".")
     if "." not in scale_str:
         scale_str_gecko = f"{dpi / 96.0:.1f}"   # e.g. "2.0" for 192 DPI, "1.5" for 144 DPI, "1.0" for 96 DPI
     else:
         scale_str_gecko = scale_str
     ```
2. **Align WebView2 DPI awareness and scale factor in `apply-config.sh` & `install-webview2.sh`:**
   - In `apply-config.sh` under `[HKEY_CURRENT_USER\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers]` (line 254), also register `msedgewebview2.exe` if installed in the prefix (`glob` for `drive_c/Program Files (x86)/Microsoft/EdgeWebView/Application/*/msedgewebview2.exe`), setting `"~ HIGHDPIAWARE"` when `mac_retina == "y"` (or removing it when `"n"`).
   - Write the `HKCU` and `HKLM` `Software\Policies\Microsoft\Edge\WebView2\AdditionalBrowserArguments` `"Edge.exe"` value directly in `apply-config.sh` (so changing `SE_DPI` in `config.conf` updates WebView2 without re-running `install-webview2.sh`!), appending:
     `--high-dpi-support=1 --force-device-scale-factor={dpi / 96.0:g}` when `mac_retina == "y"` (and `1` when `"n"`).
3. **Set Wine Gecko DPI scale in `apply-config.sh` (lines 447–455):**
   - Update `$GECKO_PREF_DIR/se-video.js` (and check both `system32/gecko` and `syswow64/gecko` if present, plus Wine's bundled `$WINE_LIB/../../share/wine/gecko/` if Gecko loads from outside the prefix!) to write:
     ```javascript
     pref("media.hardware-video-decoding.enabled", false);
     pref("media.wmf.skip-blacklist", true);
     pref("media.autoplay.enabled", true);
     pref("layout.css.devPixelsPerPx", "2.0"); // dynamically computed from $DPI / 96.0
     ```
   - **Important check:** Verify where Wine loads `xul.dll` from! In `MetalSharp-Wine` or `Wine Staging`, if `mshtml` loads Gecko from `$WINE_BIN/../share/wine/gecko/wine_gecko-2.47.4-x86_64/` instead of `$WINEPREFIX/drive_c/windows/system32/gecko/`, Gecko also reads per-user prefs from `$WINEPREFIX/drive_c/users/<user>/AppData/Roaming/Wine/Gecko/*/prefs.js` OR `HKCU\Software\Wine\MSHTML`! Check `ls` on both paths and check `WINEDEBUG=+mshtml` for 5 seconds if needed to confirm `se-video.js` is read, or also write `user_pref("layout.css.devPixelsPerPx", "...");` into any profile `prefs.js` under `AppData/Roaming` / `LocalLow`.
   - **Visual check (ask the user — do not take screenshots automatically):** Once built and applied, pause and ask the user to hover over a ribbon button (e.g., **Extrude**) to check the Enhanced Tooltip scaling and confirm whether `devPixelsPerPx` needs `"2.0"` or `"1.0"` (if `mshtml` already applied `LogPixels` and double-scaled), or ask the user for a screenshot if needed. Keep whichever produces crisp, properly proportioned text + video filling the tooltip box!
4. Bump `STATE` in `apply-config.sh` (e.g., `ui=snappy-v9`).

### Acceptance criteria
- Hovering over ribbon tools (Extrude, Hole, Sketch) displays Enhanced Tooltips with properly proportioned text, title bar, and video/image (neither tiny 1× in a huge box nor 4× clipped).
- HomeScreen (`StartPageNew.html`) scales cleanly to fill the window with accurate click hit-testing.

---

## Phase 2: Fix Stuck Discover Webpage Overlay & Stop UI Flashing

### Why this happens (verified in `opengl-wrapper/memdc_gl.c` & `logs/start.log` lines 408489–408581)
1. **Discover / StartPage WebView2 stays overlaid over 3D/2D documents and other Backstage tabs (`wmgl_sync_remote_children`, lines 284–370, 3308–3320):**
   - `msedgewebview2.exe` embeds a cross-process child HWND (`Chrome_WidgetWin_0` / `Chrome_WidgetWin_1`) inside `Edge.exe`. In Wine `winemac.drv`, a cross-process child HWND gets its **own separate macOS child `NSWindow` floating above `Edge.exe`'s entire main `NSWindow`**, completely ignoring Win32 sibling Z-order!
   - Four bugs in `memdc_gl.c` prevent it from hiding when leaving the Discover page:
     1. **Never runs in 2D Draft or before a 3D document opens:** `wmgl_register_view` (which installs `wmgl_win_hook` and `wmgl_remote_poll_timer`) is **only** called in `wglMakeCurrent` when `!md && is_wmgl` (line 3308). Opening a 2D Draft (`.dft`) uses a Memory DC (`md != NULL`), so `wmgl_views` stays empty (`root == NULL`) and `wmgl_sync_remote_children` **never executes at all**!
     2. **Only checks `IsWindowVisible(par)`, ignoring Z-order occlusion & zero-size rects:** When Solid Edge switches from the Discover page to a document (`MDIClient` raised in Z-order via `GW_HWNDPREV`) or switches to another Backstage tab ("New", "Open", "Options"), `par` can remain `WS_VISIBLE` behind the active pane or be resized to `0×0` / moved off-screen — so `par_vis` stays `TRUE` and the floating WebView2 `NSWindow` stays stuck on top of everything!
     3. **Nested `Chrome_` parent confusion:** `enum_remote_child_cb` matches both outer `Chrome_WidgetWin_0` and inner `Chrome_WidgetWin_1` (both in `msedgewebview2.exe`). For the inner window, `GA_PARENT` is `Chrome_WidgetWin_0` rather than `Edge.exe`'s host container!
     4. **`ShowWindowAsync` race:** Under `MetalSharp-Wine`, `ShowWindowAsync(rc->hwnd, SW_HIDE)` alone can be ignored or overridden when `WebView2` processes a pending resize/focus IPC.
2. **Unfiltered `WINEVENT_INCONTEXT` hook (`wmgl_cover_winevent`, lines 929–987):**
   - `wmgl_cover_winevent` intercepts `EVENT_OBJECT_CREATE`, `DESTROY`, `SHOW`, `HIDE`, `REORDER`, and `LOCATIONCHANGE` for **every HWND in the process**.
   - Lines 950–961 set `skip_covers = TRUE` **only** for `WS_CHILD` windows unrelated to `gl_hwnd`. Every `WS_POPUP` / top-level window (tooltips, dialogs, ribbon dropdowns, QuickBar, floating dimension boxes) has `!(GWL_STYLE & WS_CHILD)`, so **`skip_covers` is `FALSE`**! Every tooltip/dialog/input-box move (`LOCATIONCHANGE`) walks ancestor siblings and calls `wmgl_fix_colorkey_radial()`.
3. **Synchronous `wglMakeCurrent` hijacking & unpainted cover flashes (`wmgl_update_view_covers` & `wmgl_force_placement_sync`, lines 386–613):**
   - Whenever an ancestor sibling (like Backstage or a docking bar) moves or toggles, `wmgl_update_view_covers` shows `MemDcGLCover` (`cover_proc` returns `1` on `WM_ERASEBKGND` and paints nothing in `WM_PAINT`, flashing raw/stale pixels) and immediately calls `wmgl_force_placement_sync()`, which **switches OpenGL contexts (`r_MakeCurrent`) twice synchronously inside the WinEvent callback** (firing every ~10 ms in `logs/start.log`!).
4. **250 ms full-window-tree `EnumChildWindows` polling (`wmgl_remote_poll_timer`, lines 315–385, 1041–1042):**
   - Polls `EnumChildWindows(root, ...)` every 250 ms forever on the UI thread, generating hundreds of `wineserver` round-trips per second across Codejock's deep HWND hierarchy.
5. **Colorkey `WM_PAINT` region teardown (`colorkey_wndproc`, lines 851–864):**
   - Calls `SetWindowRgn(hwnd, NULL, FALSE)` before every `WM_PAINT` and `SetWindowRgn(hwnd, rgn, FALSE)` after every `WM_PAINT`, reshaping the macOS `NSWindow` twice per paint (fully replaced in Phase 3).

### Files to modify
- `opengl-wrapper/memdc_gl.c` (lines 284–613, 929–1044, 3308–3320)

### Step-by-step instructions
1. **Fix `wmgl_sync_remote_children` so the Discover WebView2 NEVER stays stuck overlaid:**
   - **Activate on startup / 2D as well as 3D:** Install `wmgl_win_hook` on the main UI thread on the **very first** WGL call (`wglChoosePixelFormat` / `wglCreateContext` / `wglMakeCurrent`, **including** when `md != NULL` for 2D Memory DCs!), and discover `Edge.exe`'s top-level main frame `root` via `EnumThreadWindows(GetCurrentThreadId(), ...)` (matching a visible top-level window of `GetCurrentProcessId()` with `WS_OVERLAPPEDWINDOW` / caption, cached in `static HWND se_main_root;`) whenever `wmgl_views` has no `gl_hwnd` yet!
   - **Track only top-most cross-process child roots & walk to the in-process `Edge.exe` host HWND:**
     - In `enum_remote_child_cb`: match any child HWND where `cpid != GetCurrentProcessId()`, **skipping** children whose `GA_PARENT` also belongs to `cpid` (so we only track the outer `Chrome_WidgetWin_0` container, not its inner Chromium sub-windows!).
     - Walk `host_par = GetAncestor(rc->hwnd, GA_PARENT)` upward until `GetWindowThreadProcessId(host_par, &hpid)` equals `GetCurrentProcessId()`.
   - **Compute true visibility (`should_show`) of `host_par` inside `root`:**
     `should_show` is `TRUE` **if and only if ALL three hold**:
     1. `IsWindowVisible(host_par)` is `TRUE` and `!IsIconic(root)`.
     2. `GetClientRect(host_par, &hr)` has `(hr.right - hr.left) > 4 && (hr.bottom - hr.top) > 4`, and when mapped to screen coordinates (`MapWindowPoints`), intersects `root`'s client area with positive width/height.
     3. **No in-process Z-order occluder covers `host_par`:** Walk `anc` from `host_par` up to `root` (`anc != root`). For each `anc`, iterate `for (sib = GetWindow(anc, GW_HWNDPREV); sib; sib = GetWindow(sib, GW_HWNDPREV))`: if `sib` belongs to `GetCurrentProcessId()`, `IsWindowVisible(sib)`, `!(GetWindowLongPtrW(sib, GWL_EXSTYLE) & WS_EX_TRANSPARENT)`, and `sib`'s `GetWindowRect` covers ≥ 50% of `host_par`'s screen rect (e.g., `MDIClient` when a 3D Part or 2D Draft is active, or another Backstage tab page like "New" / "Open"!), then **`should_show = FALSE`**!
   - **Hide/restore reliably under `MetalSharp-Wine`:**
     - When `!should_show`: if `child_vis` or `!rc->forced_hidden`, set `rc->forced_hidden = TRUE`, save `rc->saved_rect` (relative to `host_par`), call `ShowWindowAsync(rc->hwnd, SW_HIDE)`, **and** clip/move `host_par` or `rc->hwnd` (`SetWindowPos(rc->hwnd, NULL, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW | SWP_ASYNCWINDOWPOS)`) so macOS WindowServer immediately removes the floating `NSWindow`! Also, if `msedgewebview2.exe` re-shows `rc->hwnd` while `!should_show`, re-apply hide on the next `SHOW` / `REORDER` / `LOCATIONCHANGE` event.
     - When `should_show && rc->forced_hidden`: set `rc->forced_hidden = FALSE`, restore `rc->hwnd` position `(0, 0)` inside `host_par`, and call `ShowWindowAsync(rc->hwnd, SW_SHOWNA)` + `SWP_SHOWWINDOW`.
2. **Filter `wmgl_cover_winevent` strictly to relevant HWNDs (eliminates UI thrashing):**
   - Ignore `WS_POPUP` / non-child windows (`!(style & WS_CHILD)`) for `wmgl_update_view_covers` unless `hwnd == root`. Top-level `WS_POPUP` dialogs, menus, QuickBars, and tooltips have their own macOS `NSWindow` above the main window and **never** need `MemDcGLCover` cutouts inside `gl_hwnd`!
   - Trigger `wmgl_sync_remote_children` when `EVENT_OBJECT_CREATE`, `DESTROY`, `SHOW`, `HIDE`, `REORDER`, or `LOCATIONCHANGE` fires on `root` or on a container child (level 1–3 under `root`, such as `MDIClient`, Backstage, or `host_par`), plus **one** 150 ms & 500 ms one-shot timer settle check after any `SHOW` / `HIDE` / `REORDER` — **not** an unconditional 250 ms infinite `EnumChildWindows` loop!
3. **Debounce `wmgl_force_placement_sync` out of `WINEVENT_INCONTEXT`:**
   - Never call `wmgl_force_placement_sync(v)` synchronously inside `wmgl_update_view_covers` when triggered from `wmgl_cover_winevent` during `LOCATIONCHANGE` / `REORDER` bursts. Instead, mark `v->needs_placement_sync = TRUE` and schedule the 16 ms coalesced timer (`wmgl_deferred_sync_timer`) so `r_MakeCurrent` runs **once** at idle between messages, never mid-paint or mid-WindowPos!
4. **Paint `MemDcGLCover` cleanly instead of leaving uninitialized background:**
   - In `cover_proc` (lines 435–447), keep `HTTRANSPARENT` for mouse pass-through while filling `WM_PAINT` (`FillRect(hdc, &ps.rcPaint, bg_brush)`) with a solid neutral brush matching Solid Edge's UI chrome so transient frames never flash black/garbage.

### Acceptance criteria
- Launching Solid Edge onto the Discover / HomeScreen page and opening **either** a 3D Part/Assembly **or** a **2D Draft (`.dft`)** — or switching between File Backstage tabs (**Discover / Learn / Home** ↔ **New / Open / Options**) — **always** hides the Discover webpage cleanly with zero leftover overlay, and restores it when clicking back to Discover/Home.
- Switching tabs, opening/closing File Backstage, resizing panes, and hovering over tools produces **zero** viewport/UI flicker.
- `MEMDC_GL_DEBUG=1` shows zero `wmgl cover` / `wmgl placement sync` spam when moving popups, tooltips, or dialogs over the viewport.

---

## Phase 3: Fix Black Square Around Right-Click Radial Menu & Black Boxes Under Tools

### Why this happens (verified in `winemac.drv/surface.c`, `cocoa_window.m`, & `memdc_gl.c`)
1. **Upstream `winemac.drv` bug on macOS:**
   - In `winemac.drv`, `SetLayeredWindowAttributes(hwnd, crKey, alpha, LWA_COLORKEY)` creates an opaque `kCGImageAlphaNoneSkipFirst` `colorImage` masked by a 1-bit `CGImageMaskCreate` (`shapeImage`) via `CGImageCreateWithMask` (`cocoa_window.m:405`) while leaving `window.usePerPixelAlpha = NO`. On modern macOS CoreAnimation, masked-out pixels render as **opaque black (`#000000`)**.
   - In contrast, **window regions (`SetWindowRgn` → `CAShapeLayer` mask)** and **`UpdateLayeredWindow(..., ULW_ALPHA)` (`kCGImageAlphaPremultipliedFirst` + `usePerPixelAlpha = YES`)** both render true transparency on macOS!
2. **Five bugs in `memdc_gl.c`'s current colorkey workaround (lines 615–927, 3140–3204):**
   - **Bug 1 (Missing DLLs):** `is_colorkey_dll_name` only patches 5 hardcoded DLLs (`control.dll`, `jengine.dll`, `partDcxdm.dll`, `hbr.dll`, `cmdspt.dll`). Binary scan of `Program/` proves **`ToolkitPro2410vc170x64U.dll` imports both `SetLayeredWindowAttributes` and `UpdateLayeredWindow`** — and Codejock ToolkitPro creates all QuickBars (floating bars under active tools!), ribbon popups, mini-toolbars, and drop shadows! Environment DLLs (`draftDcx.dll`, `asmDcx.dll`, `psmDcx.dll`, etc.) are also unhooked.
   - **Bug 2 (Radial Menu non-square & color key):** `wmgl_fix_colorkey_radial()` (lines 662–666) aborts if `crKey != 0` or `abs(w - h) > 4`. In `user.reg`, `[UI\RadialMenu Options]` has `"Pallet Enabled"=dword:00000001`, making the Radial Menu window **non-square (`w != h`)**, so `wmgl_fix_colorkey_radial` returns immediately without setting a region!
   - **Bug 3 (`BitBlt` from layered `wdc` fails):** `apply_colorkey_pixel_rgn()` (line 736) calls `BitBlt(memdc, ..., GetDCEx(hwnd, DCX_WINDOW), ...)`. Under Wine `win32u`, reading back from a `WS_EX_LAYERED` window DC either returns `0x00000000` (matching `crKey == 0`, so `non_key_px == 0` and no region is applied!) or fails when drawing happens outside `WM_PAINT` (e.g., `GetDC(hwnd)` on mouse-move/timer).
   - **Bug 4 (`SetWindowRgn(NULL)` flash):** `colorkey_wndproc` (line 853) removes the window region (`SetWindowRgn(hwnd, NULL, FALSE)`) before every `WM_PAINT`, flashing the black square on every hover over the Radial Menu.
   - **Bug 5 (Codejock `XTPShadow` windows):** Codejock `ToolkitPro2410vc170x64U.dll` spawns `XTPShadow` layered popup windows beneath floating toolbars/QuickBars/dropdowns, which can appear as black rectangles under tools.

### Files to modify
- `opengl-wrapper/memdc_gl.c` (lines 615–928, 3138–3255)
- `apply-config.sh` (optional QuickBar/Shadow registry defaults if confirmed in Step 1)

### Step-by-step instructions
1. **Step 3.1 — Add a 15-line diagnostic logger (`MEMDC_GL_DEBUG_LAYERED=1`) and run a 15-second capture first:**
   - Hook `user32.dll!SetLayeredWindowAttributes` **and** `user32.dll!UpdateLayeredWindow` **globally** via a 12-byte inline jump trampoline (or patch IAT across **every** loaded module in `LdrRegisterDllNotification` + initial `EnumProcessModules` / `PEB->Ldr` walk, removing the 5-DLL `is_colorkey_dll_name` whitelist and raising `patched_ck_mods` from `8` to `256`).
   - Log `(hwnd, className, style, exstyle, w, h, crKey, bAlpha, dwFlags, callerModule)` when `MEMDC_GL_DEBUG_LAYERED=1`.
   - Launch Solid Edge, open a part, select a tool (e.g. Extrude / Line) to show the QuickBar ("black box under tools"), and hold Right-Click to open the Radial Menu ("tooltip ring"). Read `logs/start.log` to confirm the exact window classes, dimensions, and `LWA_COLORKEY` / `ULW_*` flags used by both!
2. **Step 3.2 — Suppress broken shadow popups (`XTPShadow` / `SysShadow`):**
   - In `wmgl_cover_winevent` (`EVENT_OBJECT_CREATE` / `EVENT_OBJECT_SHOW`) and in the global `UpdateLayeredWindow` / `SetLayeredWindowAttributes` hooks: check `GetClassNameW(hwnd)`. If the class is `XTPShadow` (case-insensitive prefix `XTPShadow` or `SysShadow`), immediately hide/empty it (`SetWindowRgn(hwnd, CreateRectRgn(0, 0, 0, 0), FALSE)` + `ShowWindow(hwnd, SW_HIDE)`) behind `MEMDC_GL_HIDE_SHADOWS=1` (default ON).
3. **Step 3.3 — Fix `LWA_COLORKEY` windows cleanly without `SetWindowRgn(NULL)` flashing:**
   - Replace `colorkey_wndproc` + `apply_colorkey_pixel_rgn` + `wmgl_fix_colorkey_radial` with an **offscreen `WM_PRINT` / redirected-paint capture** (`MEMDC_GL_COLORKEY_FIX=1`, default ON):
     1. **Never call `SetWindowRgn(hwnd, NULL, FALSE)` before `WM_PAINT`!** (That caused both the black-square flash and clipped `GetDC` reads.)
     2. In `colorkey_wndproc`, intercept `WM_PAINT` (and also schedule a 16 ms post-show / post-invalidate capture when `WM_ERASEBKGND`, `WM_TIMER`, `WM_MOUSEMOVE`, or `EVENT_OBJECT_SHOW` occurs on a tracked `LWA_COLORKEY` HWND, in case the control paints via `GetDC(hwnd)` outside `WM_PAINT`!):
        - Allocate/reuse a cached 32-bit top-down `DIBSection` (`w × h`) per `se_ck_wnd` slot, pre-filled every capture with the exact `crKey` (`key_rgb`) so any unpainted pixel defaults to transparent!
        - Render the window directly into `memdc` via `SendMessageW(hwnd, WM_PRINT, (WPARAM)memdc, PRF_ERASEBKGND | PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN)` (guarded by `s->in_print = TRUE` so `colorkey_wndproc` passes `WM_PRINT` / `WM_PRINTCLIENT` / `WM_ERASEBKGND` straight to `orig_proc`).
        - Also let normal `WM_PAINT` draw to screen (or `BeginPaint` → `BitBlt` from `memdc` → `EndPaint` so the control only paints **once**, not twice!).
        - Scan `bits` for spans where `(pixel & 0x00FFFFFFu) != key_rgb` (works for **any** `crKey`, **any** window size/aspect ratio including Radial Menu + Pallet, and **any** rounded-corner QuickBar!).
        - Hash the resulting `RECT` spans (`uint64_t rgn_hash`). **Only call `SetWindowRgn(hwnd, rgn, TRUE)` when `rgn_hash != s->last_rgn_hash`!** When hovering wedges on the Radial Menu, the outer silhouette doesn't change, so `SetWindowRgn` is called **once** on open and **zero times** while hovering — zero flicker, zero black square!
     3. **Fallback if a control ignores `WM_PRINT`:** If `WM_PRINT` leaves 100% of pixels equal to `key_rgb` (`non_key_px == 0`), hook `BeginPaint`/`EndPaint` (or redirect `WM_PAINT`'s `wParam` HDC for MFC/Codejock windows that honor `wParam` HDC, or intercept `BitBlt` into the window's client `HDC`!) so we capture the exact DIB that Solid Edge blits into the Radial Menu / QuickBar!

### Acceptance criteria
- Holding Right-Click in Part, Assembly, Sketch, and Draft shows the **round Radial Menu ring (and its top/bottom palette if enabled) with zero black square around or inside it**, and hovering wedges does not flash.
- Selecting tools in 3D and 2D (Extrude, Hole, Line, Circle, Smart Dimension) shows the QuickBar / floating command bars with **zero black boxes underneath or around corners**.
- `./opengl-wrapper/tests/run-memdc-test.sh` still passes 100%.

---

## Phase 4: Fix Insanely Slow 2D Drawing, Putting Measures & Draft/Sketch

### Why this happens (proven in `logs/start.log` lines 380–600)
In 2D Draft (`sheetvw.dvx`) and 2D Sketch/Hybrid (`RENDER.DLL+0x8f503` / `0x8f68a`), Solid Edge creates a **full-viewport `2966×1337` (15.86 MB) Memory DC** (`PFD_DRAW_TO_BITMAP`, format 8, 32-bit BGRA).
Currently in `opengl-wrapper/memdc_gl.c`, **every single 2D line, cursor rubberband, or dimension/measure update** triggers:
1. `wglMakeCurrent(mem_hdc, rc)` (line 3299) → `seed_memdc(md)` → `GdiFlush()` + `glDrawPixels(2966, 1337)` into `GL_FRONT_AND_BACK` (**16 MB upload × 2 buffers = 32 MB write**).
2. `glFlush()` (line 3632) → `copy_back(md, CB_FLUSH)` → **16 MB synchronous `glReadPixels` GPU stall**.
3. `glFinish()` (line 3668) → `r_glFinish()` + `copy_back(md, CB_FINISH)` → **16 MB synchronous `glReadPixels` GPU stall**.
4. `wglMakeCurrent(NULL, NULL)` (line 3290) → `copy_back(old, CB_MAKECURRENT)` → **ANOTHER 16 MB synchronous `glReadPixels` 0 ms later** even though nothing was drawn after `glFinish()`! (`start.log` literally shows two identical `copied 2966x1337 to memory DC` lines after every single `glFinish`!)

### Files to modify
- `opengl-wrapper/memdc_gl.c` (`struct memdc` lines 123–131, `seed_memdc` lines 1494–1578, `copy_back` lines 1581–1664, `wglMakeCurrent` lines 3271–3322, `glFlush` lines 3607–3633, `glFinish` lines 3635–3675, `wglGetProcAddress` lines 3969–4003)
- `opengl-wrapper/gen-def.py` (only if adding `glClear`, `glDrawArrays`, `glDrawElements` exports to `ABGEFANGEN`)
- `mcp/bridge/sebridge.cs` & `bench/run.sh` (add a 2D sketch/draft benchmark so before/after ms are measured!)

### Step-by-step instructions
1. **Step 4.1 — Add a 2D benchmark in `mcp/bridge/sebridge.cs` & `bench/run.sh`:**
   - Add a `bench2d` command in `sebridge.cs` that opens/creates an ISO Metric Draft (`.dft`) or Part Sketch, draws 20 lines/rectangles + places dimensions or runs 30 `View.Pan` / `View.Zoom` / `Sheet.Views` updates, and returns `median_ms` and `p95_ms`. Run it once before editing `memdc_gl.c` and record the baseline in `docs/performance-log.md`.
2. **Step 4.2 — Track `gl_dirty` per `struct memdc` to eliminate duplicate `copy_back` readbacks (`MEMDC_GL_LAZY_MEMDC=1`, default ON):**
   - Add `BOOL gl_dirty;` and `BOOL seeded_once;` to `struct memdc`.
   - Set `md->gl_dirty = FALSE;` at the end of `copy_back()` and at the end of `seed_memdc()`.
   - Set `md->gl_dirty = TRUE;` whenever `md = current_md()` is non-NULL in any GL draw/clear operation:
     - Already intercepted in `memdc_gl.c`: `glBegin`, `glCopyPixels`, `glDrawPixels`, `glCallList`, `glCallLists`, `my_BlitFramebuffer` (when `dfb == 0`).
     - Add lightweight wrappers in `memdc_gl.c` + `gen-def.py` (`ABGEFANGEN`) + `wglGetProcAddress` for: `glClear`, `glDrawArrays`, `glDrawElements`, `glDrawRangeElements`, `glRectf`, `glRectd`, `glRecti`, `glBitmap`. Each wrapper is 2 lines on the hot path:
       ```c
       struct memdc *md = (tls_cur != TLS_OUT_OF_INDEXES) ? TlsGetValue(tls_cur) : NULL;
       if (md) md->gl_dirty = TRUE;
       r_glClear(mask);
       ```
   - In `wglMakeCurrent` (line 3290): only call `copy_back(old, CB_MAKECURRENT)` if `old->gl_dirty` is `TRUE`! (Immediately eliminates 100% of the duplicate post-`glFinish` 16 MB readbacks seen in `start.log`.)
   - Keep `copy_back` unconditional on `wglSwapBuffers` (`CB_SWAP`) and `wglDeleteContext` (`CB_DELETE`) for safety.
3. **Step 4.3 — Skip mid-frame `glFlush` readbacks on large 2D backing-store Memory DCs:**
   - In `glFlush()` (line 3632): if `md != NULL`:
     - If `md->w * md->h >= 131072` (e.g., `> 360×360`, i.e., a full 2D viewport backing store, NOT a small icon/thumbnail) and `lazy_memdc` is enabled: just call `r_glFlush()` and **leave `md->gl_dirty = TRUE` without calling `copy_back(md, CB_FLUSH)`**! Solid Edge always calls `glFinish()`, `SwapBuffers()`, or `wglMakeCurrent(NULL, NULL)` before reading the DIB in GDI `BitBlt`, so intermediate `glFlush()` calls will no longer stall the GPU or read back 16 MB!
     - For small memory DCs (`< 131072` px, such as `memdc_test.exe`'s 64×64 test bitmaps or small thumbnails), keep `if (md->gl_dirty) copy_back(md, CB_FLUSH);` so `run-memdc-test.sh` and small thumbnails that only call `glFlush()` continue to pass!
4. **Step 4.4 — Strip-hashed incremental `seed_memdc` (eliminate redundant 16 MB `glDrawPixels` uploads):**
   - Add `uint64_t *strip_hashes; int n_strips, hash_w, hash_h;` to `struct memdc` (1 strip = 16 rows of the DIB).
   - Write a fast helper `hash_dib_strip_64(const BYTE *ptr, size_t bytes)` (stride 8 bytes `uint64_t` FNV-1a/multiply-xor — hashes 16 MB in `< 0.3 ms`!).
   - At the end of `copy_back()` (right after `glReadPixels` writes into `ds.dsBm.bmBits`), compute and store `md->strip_hashes[0 .. n_strips-1]` and set `md->seeded_once = TRUE`.
   - At the start of `seed_memdc(md)` (line 1494):
     - If `md->seeded_once && md->hash_w == w && md->hash_h == h`:
       - Hash each 16-row strip of `ds.dsBm.bmBits` and find `first_changed_strip` and `last_changed_strip`.
       - **If no strip changed (`first_changed_strip < 0`):** **return immediately!** Zero `GdiFlush`, zero GL state queries, zero `glDrawPixels`!
       - **If only strips `[s0 .. s1]` changed:** update `md->strip_hashes[s0..s1]` and upload **only rows `[y0 .. y1)`** (`win_pos(0, y0)` + `r_glDrawPixels(w, y1 - y0, GL_BGRA, GL_UNSIGNED_BYTE, row_ptr)`), and draw into `GL_FRONT` (or `draw_buf`) rather than `GL_FRONT_AND_BACK` when the memory DC format is single-buffered!
   - Free `md->strip_hashes` if `md` is ever cleaned up.
5. **Step 4.5 — Add `seed_memdc` counters to `MEMDC_GL_PERF=1`:**
   - Track `seed_calls`, `seed_skipped`, `seed_partial`, and `seed_ms` in `perf_tick()` so `bench/run.sh` logs the exact skip rate.

### Acceptance criteria
- `./opengl-wrapper/tests/run-memdc-test.sh` passes 100% (including GDI+GL mixed memory DC tests, font outlines, and buffer regions).
- In 2D Draft and 2D Sketch, drawing lines/circles/rectangles and dragging/placing Smart Dimensions (`putting measures`) is smooth and responsive, with `seed_skipped` > 90% when GDI hasn't touched the DIB and zero duplicate `copy_back` lines per `glFinish`.
- `View.SaveAsImage` and ViewCube labels still render identically.

---

## Phase 5: Fix Slow Dialog Boxes & Toolbar/Popup Opening (`d2d1.dll` CPU Fast-Path)

### Why this happens (verified in `d2d1-build/patches/0002` & `0003`)
When Solid Edge opens a dialog box, QuickBar, Measure dialog, or new environment ribbon, Codejock ToolkitPro draws 15–80 icons using the pattern:
`D2D1CreateFactory` → `CreateWicBitmapRenderTarget(wic_bitmap)` → `BeginDraw` → `[Clear]` → `CreateSvgDocument` → `DrawSvgDocument` → `EndDraw` → `Release` all.
Even when `0003-d2d1-svg-raster-cache.patch` hits 100% in RAM:
1. `CreateWicBitmapRenderTarget` still initializes a full `ID2D1Device`, `ID2D1DeviceContext`, DXGI render-target `ID3D10Texture2D`, and staging `readback_texture` on the GPU.
2. `DrawSvgDocument` uploads the cached CPU BGRA pixels to a third GPU `ID3D10Texture2D` (`CreateBitmap`) and submits a GPU quad draw.
3. `EndDraw` (`d2d_wic_render_target_present` in `wic_render_target.c:48–98`) copies to `readback_texture` and calls **`ID3D10Texture2D_Map(READ)`**, stalling the main UI thread on a synchronous Metal/Vulkan GPU fence just to copy those exact BGRA pixels back into `IWICBitmap`!

### Files to modify
- `d2d1-build/patches/0004-d2d1-wic-cpu-svg-fastpath.patch` (new patch against Wine 11.21 `dlls/d2d1/`)
- `d2d1-build/build.sh` (apply patch `0004` right after `0003`)

### Step-by-step instructions
1. **Inspect Wine 11.21 `dlls/d2d1/wic_render_target.c` and `dlls/d2d1/svg.c`:**
   - Unpack `downloads/wine-11.21.tar.xz` into a temporary directory, apply patches `0001`, `0002`, and `0003` as `d2d1-build/build.sh` does (lines 52–65), and read `wic_render_target.c` completely (~330 lines).
2. **Design `0004-d2d1-wic-cpu-svg-fastpath.patch` (gated by `D2D1_WIC_SVG_FASTPATH`, default `1`, `0` disables):**
   - **Goal:** When a `d2d_wic_render_target` is created (`d2d_wic_render_target_init`), **defer creating the D3D10 textures + inner `dxgi_inner` render target** until a non-fast-path GPU method actually needs it (`ensure_gpu_target(render_target)`), OR intercept the `IWICBitmap` render target vtable directly!
   - **Check `wic_render_target.c`'s architecture carefully:**
     - In Wine's `d2d1`, `d2d_wic_render_target_init` creates `dxgi_inner` (`d2d_d3d_render_target_create`) and delegates `ID2D1RenderTarget` methods to `dxgi_inner` via `QueryInterface` / aggregation!
     - Verify how `factory.c` (`d2d_factory_CreateWicBitmapRenderTarget`) returns the `ID2D1RenderTarget **render_target`: it queries `render_target->dxgi_inner` for `IID_ID2D1RenderTarget`!
     - Therefore, the cleanest, lowest-risk way to implement the fast path in `d2d1` is **inside `d2d_device_context` (`device.c`) + `wic_render_target.c` + `svg.c`**:
       1. Reuse a **small per-thread pool of `(width, height)` D3D10 render-target + readback textures** (or skip GPU draw + `ID3D10Texture2D_Map` completely!):
       2. Look at `d2d_wic_render_target_present` (`wic_render_target.c:48`): `d2d_d3d_render_target_init` passes `present_callback = d2d_wic_render_target_present` and `callback_context = render_target`!
       3. Track on `struct d2d_device_context`:
          - `unsigned int op_count;` (incremented in every drawing call: `DrawLine`, `DrawRectangle`, `FillRectangle`, `FillGeometry`, `DrawBitmap`, `DrawGlyphRun`, etc.)
          - `BOOL cpu_cleared; D2D1_COLOR_F clear_color;` (set on `Clear`)
          - `unsigned char *cpu_svg_bgra; unsigned int cpu_svg_w, cpu_svg_h;` (populated by `d2d_svg_document_draw` when `target` is a WIC render target and `op_count == 0`, **without** calling `CreateBitmap` or `DrawBitmap` on the GPU!).
       4. In `EndDraw`: if the target is a `d2d_wic_render_target` and **only** `Clear` (optional, transparent `a == 0`) + one `DrawSvgDocument` occurred (`op_count == 0 && cpu_svg_bgra != NULL` matching `wic_rt->width × wic_rt->height`):
          - Lock `wic_rt->bitmap` with `IWICBitmap_Lock(..., WICBitmapLockWrite, &lock)` and `memcpy` each row of `cpu_svg_bgra` straight into the WIC bitmap buffer! **Skip `Flush`, skip `CopyResource`, and skip `ID3D10Texture2D_Map` completely!**
          - If *any* other draw call happens after `DrawSvgDocument` (`op_count > 0`), lazily flush `cpu_svg_bgra` via `CreateBitmap` + `DrawBitmap` first so mixed drawing still renders 100% identically on the GPU!
       5. **Pool `d2d_wic_render_target` D3D10 texture pairs by `(width, height)` per shared D3D10 device** (e.g., 16-slot cache for common icon sizes `16×16`, `24×24`, `32×32`, `48×48`, `64×64`, `128×128`) so `CreateWicBitmapRenderTarget` doesn't allocate and destroy two Metal/Vulkan `ID3D10Texture2D` objects per icon!
3. **Wire `0004` into `d2d1-build/build.sh` and test:**
   - Run `./d2d1-build/build.sh --install` (verify no local paths leak check at line 101 passes!).
   - Log `wic_cpu_fastpath_hits` in `+d2dstat` so it can be verified with `WINEDEBUG=+d2dstat`.

### Acceptance criteria
- `./d2d1-build/build.sh --install` succeeds cleanly.
- Ribbon icons, Backstage icons, tree-view icons, and dialog icons all render identically (no blank or corrupted icons).
- Dialog boxes (Options, Hole, Extrude, Measure, Draft View Wizard) open noticeably faster without GPU readback stalls on the UI thread.

---

## Phase 6: Speed Up HomeScreen (WebView2) & Unify MSync Runtime

### Why this happens (verified in `install-webview2.sh`, `env.sh`, `app/launcher.sh`, & `logs/start.log`)
1. **WebView2 flags throttle rendering (`install-webview2.sh` line 16):**
   - Current flags: `--no-sandbox --disable-gpu --disable-gpu-compositing --disable-direct-composition --disable-d3d11 --disable-software-rasterizer --in-process-gpu`.
   - Passing both `--disable-gpu` and `--disable-software-rasterizer` forces unaccelerated CPU rasterization at 6 megapixels (2× Retina) under Rosetta, while background Edge features (SmartScreen, Translate, MediaRouter, OptimizationHints) still spin up in Chromium processes.
2. **CLI `./start.sh` & `.app` MetalSharp/MSync configuration (`env.sh`, `app/launcher.sh`):**
   - Both `./start.sh` (`env.sh`) and `app/launcher.sh` now default to `MetalSharp-Wine-x86_64.app` (`WINEMSYNC=active`, `SE_D3D_BACKEND=mullion` / DXMT, `SE_GL_BACKEND=winemetalgl`).
   - However, `logs/start.log` prints `Failed to set Metal cache path, fallback to system default` because `DXMT_METAL_CACHE_PATH` / `MTL_SHADER_CACHE_PATH` is not configured.

### Files to modify
- `apply-config.sh` & `install-webview2.sh`
- `env.sh`, `config.conf`, & `app/launcher.sh`

### Step-by-step instructions
1. **Step 6.1 — Optimize WebView2 flags (`apply-config.sh` & `install-webview2.sh`):**
   - Add background-bloat disablement and multi-threaded raster flags to `WV2_ARGS`:
     ```
     --no-sandbox --disable-direct-composition --num-raster-threads=4 --disable-background-networking --disable-component-update --disable-sync --disable-translate --disable-extensions --disable-default-apps --disable-features=msSmartScreenProtection,Translate,MediaRouter,OptimizationHints,CalculateNativeWinOcclusion --no-first-run
     ```
   - **A/B test WebView2 GPU vs multi-threaded software compositing** on an APFS-cloned test prefix (`cp -cR prefix prefix-wv2test`):
     - **Candidate A (Multi-threaded software without `--in-process-gpu` bottleneck):** Keep `--disable-gpu --disable-gpu-compositing --disable-d3d11 --disable-software-rasterizer` (known stable under Wine `win7`) **plus** `--num-raster-threads=4` and the bloat-disablement flags above, removing `--in-process-gpu` (which does nothing when GPU is disabled except load GPU DLLs in the browser process).
     - **Candidate B (D3D11/ANGLE without DirectComposition):** Test `Version=win10` on `msedgewebview2.exe` with `DXVK` or `DXMT` and `--no-sandbox --disable-direct-composition --use-angle=d3d11` (since `DirectComposition` was the only reason DXVK failed earlier!). **Only keep Candidate B if HomeScreen renders non-blank, never crashes, and scrolls/clicks faster than Candidate A; otherwise ship Candidate A.**
2. **Step 6.2 — Configure Metal/DXMT shader caches & benchmark `staging` vs `metalsharp-x64`:**
   - In `env.sh` and `app/launcher.sh`, set writable shader cache directories inside `$WINEPREFIX/drive_c/windows/temp/metal-cache` (`mkdir -p`) via `MTL_SHADER_CACHE_PATH` and `DXMT_METAL_CACHE_PATH` so DXMT/Metal stops logging `Failed to set Metal cache path` and persists compiled Metal pipelines across launches.
   - Run `./bench/run.sh` (including both 3D `bench`, `cmd_median_ms`, and Phase 4's `bench2d`) across:
     1. `SE_RUNTIME=staging SE_GL_BACKEND=winemetalgl`
     2. `SE_RUNTIME=staging SE_GL_BACKEND=mesa`
     3. `SE_RUNTIME=metalsharp-x64 SE_D3D_BACKEND=dxvk SE_GL_BACKEND=winemetalgl` (if `runtime/MetalSharp-Wine-x86_64.app` is present)
     4. `SE_RUNTIME=metalsharp-x64 SE_D3D_BACKEND=mullion SE_GL_BACKEND=winemetalgl`
   - Log all four rows in `docs/performance-log.md`. Align `env.sh`, `config.conf`, and `app/launcher.sh` on the measured overall winner for UI + 2D + 3D responsiveness (keeping `SE_RUNTIME` configurable in `config.conf`).

### Acceptance criteria
- HomeScreen (`StartPageNew.html`) loads quickly, responds promptly to "New ISO Metric Part / Draft / Assembly" clicks, and spawns fewer idle background tasks.
- `env.sh` (`./start.sh`) and `app/launcher.sh` use consistent defaults backed by `docs/performance-log.md` numbers.

---

## Phase 7: End-to-End Verification & Regression Checklist

Before finishing, run every check below and record the results in `docs/performance-log.md`:

1. **Automated unit & benchmark suite:**
   - `./opengl-wrapper/tests/run-memdc-test.sh` → all tests **PASS**.
   - `./bench/run.sh final-ui-2d-fixes` → 3D `median_ms`, `cmd_median_ms`, `bench2d` median, and `clean quit: True (<10s)` recorded in `docs/performance-log.md`.
2. **Visual & interactive checks (pause and ask the user to verify — only ask for a screenshot if genuinely needed):**
   - [ ] **Tooltips:** Hover over ribbon commands (Extrude, Sketch, Smart Dimension) → Enhanced Tooltip text and animation/image are crisp and properly scaled at `SE_DPI=192`.
   - [ ] **HomeScreen & Discover Overlay:** Launch Solid Edge with no document argument → HomeScreen/Discover renders cleanly at 2× Retina, clicking templates (both **3D Part** and **2D Draft**) or switching Backstage tabs (**Discover** ↔ **New** / **Open**) **immediately hides the Discover webpage overlay**, and returning to File → Home/Discover restores it cleanly.
   - [ ] **UI Flashing:** Open/close File Backstage, switch Ribbon tabs, and move floating windows over the 3D viewport → zero black/white flashes.
   - [ ] **Right-Click Radial Menu:** Hold Right-Click in the 3D/2D viewport → circular tooltip ring appears **with no black square** around it; hovering wedges does not flicker.
   - [ ] **Tools / QuickBar:** Activate Extrude, Hole, Line, and Smart Dimension → **no black boxes** under QuickBars, dropdowns, or dynamic cursor input boxes.
   - [ ] **2D Sketch & Draft + Measures:** Create a 2D Sketch and an ISO Metric Draft (`.dft`), draw lines/circles, drag and place multiple Smart Dimensions / Distance measures → smooth, instant cursor tracking with no multi-hundred-ms stalls.
   - [ ] **Dialogs:** Open Solid Edge Options, Hole options, and Dimension Properties → dialogs appear crisply without multi-second icon-rendering freezes.
   - [ ] **Core 3D & Lifecycle Regressions:** ViewCube labels (`TOP`/`FRONT`/`RIGHT`) visible, selection rectangle works, **Close Sketch** exits sketch mode (`MEMDC_GL_OLEMENU=fix`), `View.SaveAsImage` outputs valid image, and quitting Solid Edge terminates `Edge.exe` cleanly within 10 seconds.
