# Solid Edge 2026 on macOS — Live Test Report (22 Dec 2026)

Follow-up report for code investigation after applying `repo-fixes.patch`, `0008-d2d1-wic-deferred-state-and-pool-clear.patch`, and the script/config fixes from `solid-edge-macos-agent-instructions.md`.

## Test Environment

- **Date:** 22 December 2026
- **Hardware / Runtime:** Apple Silicon (M4 Pro), MetalSharp Wine 17.0 (Wine `12.0-rc1` + MSync + Mullion/DXMT + WineMetalGL `4.9.1`), Solid Edge 2026 Community Edition
- **Base commit:** `beeca0d` (`beeca0d3d82d299d0cc2bb8e8f963c40d6a5928f`)
- **Active prefix state (`prefix/.se-config-state`):**
  `runtime=ms17;retina=1;dpi=192;fonts=selawik-v3;notch=y;ui=snappy-v17;pdf=v5;uprof=v1;boot=v1;ks=v5;ksscale=2.5;profile=quality;tier1=default;std=ISO Metric;owner=;org=;ksinst=1`
- **Deployed DLLs verified active during this session:** `cmp -s` confirmed both `opengl-wrapper/out/opengl32.dll` (320,372 bytes) and `d2d1-build/out/d2d1.dll` (631,808 bytes) matched the files deployed in `prefix/` (copied at 22:26, `start.log` updated at 22:35).

### Working-Tree Changes Present on Top of `beeca0d`

- **From `repo-fixes.patch` + refinements:** Findings 1, 2, 3, 4 (partial), and 9 applied; `rpix_mark_draw_dirty()` returns early for offscreen FBOs before marking `front_dirty`; `check_wmgl_vp()` disables `MEMDC_GL_RETINA_VIEWPORT=0` on WineMetalGL with a one-time warning (safe from `DllMain`, without calling `wglGetProcAddress`); `br_ready()` in `bufregion.c` avoids caching failure when no GL context is current; unconditional skip/mismatch warnings for binary patches.
- **From `0008-d2d1-wic-deferred-state-and-pool-clear.patch`:** Findings 6 and 7 applied in `d2d1-build/patches/` and built into `d2d1.dll`.
- **Scripts/docs:** Findings 5, 10, 11, 12, 13, 14, 15 applied (`balanced` alias for `quality`, `fast` keeps `SE_RETINA_VIEWPORT=1`, `SE_DEBUG=1` added, anonymizer/checksum/update/error-trap fixes).
- **Pre-existing local edits NOT in `beeca0d`:**
  - `MEMDC_GL_MAXFRAME_FIX=1`: `maxframe_wndproc` subclasses `EngineFrame` (`opengl-wrapper/memdc_gl.c:5560-5670`) handling `WM_GETMINMAXINFO`, `WM_NCCALCSIZE`, `WM_SIZE`, and `WM_WINDOWPOSCHANGED`.
  - `UseNotchArea=y` in `apply-config.sh` (macOS notch work-area alignment).
  - Generated `Segoe UI` and `Calibri` TTF aliases derived from Selawik (`fonts=selawik-v3` in `apply-config.sh`).

### Notable Lines from `logs/start.log` (this session)

```text
info:  Failed to set Metal cache path, fallback to system default   (repeated for Edge.exe and SEPropDB.exe)
info:  Maximum supported feature level: D3D_FEATURE_LEVEL_11_1
info:  Using feature level D3D_FEATURE_LEVEL_10_0
err:   nvapi: function id 412753887 not implemented
err:   nvapi: function id 2001381762 not implemented
```

### OpenGL Wrapper Test Baseline (`opengl-wrapper/tests/run-memdc-test.sh`)

- Pre-patch DLL: **4 failures** (`x=18 (mod 4=2)`, `x=19 (mod 4=3)`, odd-width `65x64` last column `(64,32)`, and `Arial 400 'W'` `1007/1234`).
- Newly built DLL (active in this session): **1 failure** — all new Finding 1 (`x=16..19`, odd-width `65x64`) and Finding 3 (`KTX+scissor`) checks pass; only the pre-existing `Arial 400 'W'` (`1007 of 1234 pixels`) fails identically before and after.

---

## Observed Issues on macOS

### 1. Placing dimensions is slow (laggy) in Drawing (Draft) view

- **Observed (MAC):** Placing dimensions in Drawing (Draft) view is noticeably slow and laggy.
- **Code pointers & hypotheses to investigate:**
  - `opengl-wrapper/memdc_gl.c`:
    - `hash_memdc_strip()` (`:3072`) was just changed from `i += 2` to full-pixel hashing (`i++` plus trailing odd pixel); check the CPU cost when Draft does frequent `seed_memdc()` (`:3120`) / `copy_back()` (`:3354`) passes during live dimension previews.
    - `rpix_mark_draw_dirty()` (`:2265`) and `wmgl_present_or_flush()` (`:6366`): check whether the extra `front_dirty` markings from Finding 2 now trigger extra `r_SwapBuffers()` calls or 8 ms `wmgl_front_flush_timer` (`:6306`) coalescing stalls during interactive Draft rubber-banding.
    - `apply_colorkey_pixel_rgn()` (`:1491`) and `se_SetLayeredWindowAttributes()` (`:1633`): check if floating dimension command bars or tooltips re-run `PrintWindow` + pixel scans during cursor movement.
  - `d2d1-build/patches/0007-d2d1-lazy-wic-gpu-and-dc-pool.patch` and `0008`: check `BindDC` / WIC pool hit rates and whether deferred flushes add overhead when Draft UI redraws rapidly.

### 2. Selecting a tool on cold boot hangs for 5–10 seconds

- **Observed (MAC):** On cold boot, selecting a tool usually hangs for 5–10 seconds.
- **Code pointers & hypotheses to investigate:**
  - **Metal shader cache path warning:** `logs/start.log` logs `info: Failed to set Metal cache path, fallback to system default` repeatedly. Check `env.sh:96-98` (`MTL_SHADER_CACHE_PATH`, `DXMT_METAL_CACHE_PATH`, `MULLION_SHADER_CACHE_PATH`) — they are set to the Unix path `$WINEPREFIX/drive_c/windows/temp/metal-cache`. Confirm what path format/variable Mullion/DXMT expects (Windows vs Unix, writable permissions, or fallback causing shader recompilation on cold start).
  - `opengl-wrapper/memdc_gl.c`:
    - `trnsup_dll_notify_cb()` (`:5884`) + `patch_colorkey_module()` (`:5307`): scans IATs of every newly loaded non-system DLL when a tool or environment loads for the first time.
    - `setup_jview_hook()`, `setup_olemenu_fix()`, and `xtp_alloc_bitmap_chunked()` (`:2778`): check whether first-time initialization or atlas growth blocks the UI thread.
  - `d2d1` (`0003`/`0006`/`0007`/`0008`): first-time `nsvgParse` + rasterization for newly revealed ribbon/command-bar SVG icons.
  - Wine Gecko / WebView2 Enhanced Tooltips initialization on first hover/tool selection.

### 3. Selecting Smart Dimension in 3D sketch is slow, and the dimension value dialog opens too slowly

- **Observed (MAC):** Selecting Smart Dimension inside a 3D sketch is slow, and the floating dialog box for entering the desired dimension value opens too slowly.
- **Code pointers & hypotheses to investigate:**
  - `opengl-wrapper/memdc_gl.c`:
    - `se_SetLayeredWindowAttributes()` (`:1633`), `se_NtUserUpdateLayeredWindow()` (`:1747`), and `apply_colorkey_pixel_rgn()` (`:1491`): check whether the dimension value input box or QuickBar triggers repeated `PrintWindow`, `CreateDIBSection`, pixel scans, or `SetWindowRgn` rebuilds on show/focus.
    - `wmgl_cover_winevent()` (`:1864`), `wmgl_sync_remote_children()` (`:608`), and the settle timers: check whether creating/activating the popup causes repeated full child-window enumeration and cover churn.
    - `rpix_mark_draw_dirty()` (`:2265`) / `wmgl_present_or_flush()` (`:6366`): check if sketch highlight rendering + popup opening causes excessive front-buffer swaps or flushes.
  - `d2d1`: check WIC/DC render target creation or flush cost when the command bar and dimension dialog render.

### 4. KeyShot icon in Assembly view is empty

- **Observed (MAC):** The top-level KeyShot button icon in Assembly view is blank/empty; clicking it opens a menu where two KeyShot icons *do* display. The user notes this may be normal Solid Edge behavior.
- **Code pointers & hypotheses to investigate:**
  - Check Solid Edge Assembly ribbon / KeyShot LiveLink add-in definitions and `ToolkitPro2410vc170x64U.dll` (`xtp_alloc_bitmap_chunked()` at `memdc_gl.c:2778`) to confirm whether the parent split-button intentionally lacks an icon in Solid Edge 2026 or fails to load/blit one.
  - If an icon *is* expected, check `d2d1` patches `0004`–`0008` (WIC SVG fast-path/pool) and whether `d2d_wic_accept_svg_cpu` or `d2d_wic_flush_cpu_state` drops a specific icon size/format.

### 5. Flicker, and other models can show through when switching between documents

- **Observed (MAC):** Visible flicker and previously opened/background models can show through when switching between open documents.
- **Code pointers & hypotheses to investigate:**
  - `opengl-wrapper/memdc_gl.c` multi-view MDI occlusion/cover system:
    - `wmgl_views[]`, `wmgl_reconcile_active_view()` (`:963`), `wmgl_reconcile_active_hwnd()` (`:978`), `wmgl_cover_winevent()` (`:1864`), 3-stage settle timer (`wmgl_settle_stage`), and `MAX_WMGL_COVERS` (`8` at `:361`).
    - **Specific interaction with Finding 2 changes to check:**
      1. `rpix_mark_draw_dirty()` (`:2265`) now marks `front_dirty = TRUE` for all front-buffer draws (`glClear`, `glDrawArrays`, `glDrawElements`, `glCallList`, etc.), and `wglMakeCurrent()` syncs `current_draw_buffer` from `GL_DRAW_BUFFER`.
      2. `wmgl_on_make_current()` (`:6282`) only clears `front_dirty` when `!rc || (wmgl_pending_dc && hdc != wmgl_pending_dc)` — it does **not** clear `front_dirty` on a context/DC switch when `wmgl_pending_dc == NULL`.
      3. `wmgl_front_flush_timer()` (`:6306`, 8 ms delay) calling `r_SwapBuffers()` on a view that just became occluded/inactive could flash that document's `CAMetalLayer` over the newly active document.
      4. `wmgl_present_or_flush()` (`:6366`) does **not** call `wmgl_reconcile_active_hwnd()`, unlike `wglSwapBuffers()` (`:6334`).
  - Also check whether `MEMDC_GL_MAXFRAME_FIX=1` (`maxframe_wndproc` at `:5560-5670`) or `SetWindowRgn` interacts with MDI child redraws when switching tabs.

### 6. Resizing the main window from the bottom-right corner does not work

- **Observed (MAC):** Dragging the bottom-right corner of the Solid Edge main window does not resize it.
- **Code pointers & hypotheses to investigate:**
  - **First suspect (unstaged local change):** `maxframe_wndproc` (`opengl-wrapper/memdc_gl.c:5560-5670`, `MEMDC_GL_MAXFRAME_FIX=1`) subclasses `EngineFrame` and handles `WM_GETMINMAXINFO`, `WM_NCCALCSIZE`, `WM_SIZE`, and `WM_WINDOWPOSCHANGED` (including `SetWindowRgn(hwnd, NULL, TRUE)` when zoomed). Verify whether this interferes with non-maximized resize or corner hit-testing. Quick A/B test on Mac: `MEMDC_GL_MAXFRAME_FIX=0`.
  - Check Wine Mac Driver (`winemac.drv`) + `UseNotchArea=y` + Codejock/Solid Edge ribbon frame `WM_NCHITTEST` behavior (returning `HTBOTTOMRIGHT` vs status-bar size grip / custom non-client border).
  - Check whether any child HWND or `MemDcGLCover` sits over the bottom-right corner and swallows hit-testing (note `cover_proc` returns `HTTRANSPARENT` at `:834`, which only passes through within the same thread).

---

## Suggested Follow-up Diagnostics on Mac

Single-variable A/B checks the user can run (after closing Solid Edge and setting in `config.conf` or env before `./start.sh`):

```bash
# Isolate Issue 6 (bottom-right resize)
MEMDC_GL_MAXFRAME_FIX=0 ./start.sh

# Isolate Issues 1 & 3 (measure copy_back / seed_memdc / StretchDIBits / layered-window churn)
MEMDC_GL_PERF=1 MEMDC_GL_PERF_UI=1 ./start.sh

# Isolate Issues 1 & 3 (test if layered-window colorkey/PrintWindow hooks cause lag)
MEMDC_GL_COLORKEY_FIX=0 ./start.sh

# Isolate Issue 1 (test if full-pixel strip hashing or lazy_memdc changes Draft lag)
MEMDC_GL_LAZY_MEMDC=0 ./start.sh

# Verbose logs for Issues 2, 4, and 5 (output in logs/start.log)
SE_DEBUG=1 ./start.sh
```
