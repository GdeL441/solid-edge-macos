# Track (b): How the HUD Triggers Redraws, and Where It Breaks Under Wine

As of 2026-11-01. Static analysis (`objdump`, Python `-I`) plus evaluation of the existing relay log
`logs/mesa-zink-trace-mesa-22.0.3-p.log` (drag phase starting at line 1592872, process `016c`). No separate Wine run.
Addresses are RVAs (image base 0x180000000); “verified” = read in code or log, “inferred” = conclusion without
complete proof.

## Summary

1. **HUD_REFRESH is not handled by FlushBuffers, but by HUDController itself.** Every message to the
   3D window first passes through `JView`-vtable+0x80 (view 0x19740). This pre-filter forwards unhandled messages
   to **`IHUDController::OnMessage`** (Visual 0x1f8120). On HUD_REFRESH, `OnMessage` redraws the affected
   region **immediately** via `render.dll`'s hilite path — the exact same path as the working
   hover highlighting.
2. **This forwarding only happens when JView+0x4d0 (the view's HUD controller) is set** (view 0x19e09–0x19e14).
   JView+0x4d0 is only set in view 0x19b0b–0x19c0a, when `JGetBufferRegionLevel(features) > 1`. That is the exact
   view-cube condition from Track (c).
   - **Inferred, well-supported:** View cube and selection rectangle share **one** root cause: JView+0x4d0 stays 0.
   - The rectangle does create its own controller via corevw (JCoreView+0x4408), and corevw also posts
     HUD_REFRESH (measured: 4×). However, the message never reaches the controller because JView does not forward it
     without +0x4d0. Afterward `JView::WindowProc` swallows it.
3. The typical Wine pitfalls are **ruled out** according to the log: the registered message is delivered
   (4× `window proc … msg=c1d6` to 000500DE), there is only one thread, no PostThreadMessage, and no timer
   involved. The 44 `InvalidateRect` calls do not target the 3D window, and no `WM_PAINT` arrives at 000500DE.
4. **One relay run (user32/gdi32 only) will decide** whether `HUDController::OnMessage` is reached. See Section 5.

## 1. Mapping the Measurements (Verified)

Module bases from the `trace:loaddll` lines of the log (process 016c; 21d0 is a second process):
Visual.dll 0x1030C0000, render.dll 0x1042B0000, corevw.dvx 0x109740000, view.dvx 0x159010000,
jengine.dll 0x100A20000, control.dll 0x101320000, ACASM.DCX 0x10A2F0000.

| Log | Module+RVA | Meaning |
|---|---|---|
| `RegisterWindowMessageW(HUD_REFRESH)` → 0xC1D6, ret 1030d3cb1 | Visual+0x13cb1 | static initializer (each module has its own variable) |
| `PostMessageW(000500de, c1d6)` ret 10979eaea | corevw+0x5eaea | `IHUDTransient::Add` (0x5e970), rectangle start |
| `PostMessageW(000500de, c1d6)` ret 10979f282 | corevw+0x5f282 | counterpart `Remove` (function 0x5f110), on WM_LBUTTONUP |
| `ReleaseCapture` ret 103508612 | Visual+0x448612 | in `JDisplayWindowProc` area, on WM_LBUTTONUP |
| `PostMessageW(…, c07f/c0c8/c0b3)` ret 10aa8ec21/10aa97791/10aa8fb37 | ACASM.DCX+0x79ec21/0x7a7791/0x79fb37 | `SetFocusToGraphicView`, `SelectToolNoObjectLocated`, `FenceObjectsLocated` |
| 1320× `KillTimer`, 104× `SetTimer(000500de)` | ACASM.DCX+0x79fe58…0x7a01e5 | select command's timer per mouse move |
| Window proc of 000500DE = 0x159033E40 | view+0x23e40 | **000500DE is the JView window (3D viewport)** |

Side finding (verified): The active select command is **`JAsmSmartLocateCmd` in ACASM.DCX** (RTTI
`.?AVJAsmSmartLocateCmd@@`, `.?AVHUDGraphic@@`, `.?AVHUDClient@@`, source `aLocate\DEV\SMLOCATE.CPP`) and not
`JMSmartLocateCmd` in partDcx.dll. The structure is identical (HUDGraphic + HUDClient + IHUDTransient), but the
partDcx addresses in the main document do not match this run.

Sequence per drag (log lines relative to 1592872): WM_LBUTTONDOWN (1825) → c07f → WM_TIMER 2 → c0c8 → **Add + Post
HUD_REFRESH (2520)** → ~165× WM_NCHITTEST/WM_SETCURSOR/WM_MOUSEMOVE → WM_LBUTTONUP (7607) → ReleaseCapture →
**Remove + Post HUD_REFRESH** → c0b3. Message c1d6 is delivered to view+0x23e40 every time. Afterward there is
**not a single** GL call, no `WM_PAINT` to 000500DE, and no `InvalidateRect` on 000500DE.
The 44 `InvalidateRect` calls target Toolkit UI windows (ret ToolkitPro2410…+0x1bd8dc, etc.).

## 2. The Chain HUD_REFRESH → Drawing

```
corevw 0x5e970  IHUDTransient::Add: container {…-8006}->Add, then PeekMessageW(hwnd=JCoreView+0x1e40,
                HUD_REFRESH, PM_NOREMOVE) and, if none pending, PostMessageW(hwnd, HUD_REFRESH, 0, 0)     [verified]
        │  message loop (thread 016c) → DispatchMessage
        ▼
view 0x23f30    JView::WindowProc. Before any switch (0x242af–0x242cc):
                r = this->vtbl[0x80](this, hwnd, msg, wParam, lParam); r ≠ 0 → DefWindowProc, done        [verified]
        ▼
view 0x19740    JView-vtable+0x80 (“pre-filter”, vtable .?AVJView@@ 0x5ee18 slot +0x80)                   [verified]
                · 0x19b0b–0x19c0a: fetches HUD controller into JView+0x4d0, only if
                  JGetBufferRegionLevel(JView+0x48c) > 1 (otherwise +0x4d0 stays 0; details: hud-c-controller.md)
                · 0x19e09–0x19e14: **JView+0x4d0 == 0 → jump 0x1bdfb, returns “not handled”**
                · 0x1a32c ff.: comparison with other registered messages, rest lands at 0x1bb30
                · 0x1bb63–0x1bb92: JView+0x4d0 → IHUDController vtable+0x48 (hwnd, msg, wParam, lParam)
        ▼
Visual 0x1f9240 XIHUDController slot +0x48 = jump to HUDController-vtable+0x40                              [verified]
Visual 0x1f8120 HUDController::OnMessage (vtable .?AVHUDController@@ 0x67d418 slot +0x40)                 [verified]
                msg == HUD_REFRESH (0x1f8263):
                · drain all pending HUD_REFRESH with PeekMessageW(PM_REMOVE) (0x1f82a2)
                · GetUpdateRect(hwnd, NULL, FALSE) ≠ 0 → do nothing (WM_PAINT redraws everything anyway) (0x1f82c6)
                · view->vtbl[0x38] → QI {cb038050-…} → QI {ff156300-…} = IJRHilite;
                  only if this IJRHilite is in controller list +0x70 (i.e., registered via Attach):
                · IJRHilite->vtbl[0x90](id) (0x1f847e), returns 0x41001 (“handled”)
                WM_MOUSEMOVE/Buttons/WM_MOUSEHOVER/-LEAVE: hit-test widgets; on change either
                PostMessageW(HUD_REFRESH) (0x1f8f82/0x1f8fd0) or directly IJRHilite+0x90 (0x1f901e)
        ▼
render 0x1afd00 IJRHiliteImp@JRenderRec slot +0x90 (JRenderRec+0x18, constructor 0x1ae5ba):
                JRenderRec::SendRecorderOpcode(12, id−1) (0x1b1930)                                       [verified]
        ▼
render 0x1a3d0  JCanvas::SendOpcode (JCanvas-vtable 0x1d79c8 slot +0x60), opcode 12 → 0x1a822
                → JCanvas+8 vtable+0x10 = 0x18ff0                                                         [verified]
render 0x18ff0  fetch graphic's rect; only if JCanvas+0x108 ≠ 0: JCanvas vtable+0xc0 = 0x1b310            [verified]
render 0x1b310  redraw region immediately (backing-store restore, overlay, SwapBuffers 0x1b4a8)           [verified: calls;
                                                                                                           details not analyzed]
```

This also clarifies **who calls `FlushBuffers`**:
- `JCanvas::FlushBuffers` (0x15800, vtable+0x180) is called by `JCanvas::SendOpcode` on **opcode 5** (0x1a575–0x1a58c)
  and by JCanvas-vtable+0x140 (0x153d0, buffer refresh, switch `ENABLE_LEGACY_BUFFER_REFRESH`).
  So it uses the same recorder-opcode path (`SendRecorderOpcode`), just with a different opcode. [verified]
- FlushBuffers is the **full** render pass. It removes pending HUD_REFRESH messages only because a full frame already
  includes the HUD. At the end it posts `InvalidateRect` + `PostMessageW(DeferPaint)` if needed (0x163ec–0x16423).
  **It is not the consumer of HUD_REFRESH.** The assumption in `selection-rect-and-viewcube.md` 6.2 that drawing happens
  “only via FlushBuffers” is therefore superseded. [verified]
- `DeferPaint` (0xC094) is handled by `JView::WindowProc` at 0x246e1: counter JView+0x488, on first occurrence
  `InvalidateRect(hwnd, NULL, TRUE)`. During dragging, DeferPaint is not posted (only in the load phase,
  jengine+0x56110). [verified]

## 3. Where It Breaks

| Link | Assessment |
|---|---|
| Post of HUD_REFRESH (corevw Add/Remove) | **works** (log) |
| Delivery to JView::WindowProc (registered message, same thread) | **works** (log: 4× `msg=c1d6` to view+0x23e40) |
| Pre-filter view 0x19740 → HUDController::OnMessage | **Main suspect:** only when JView+0x4d0 ≠ 0. Without this value, the pre-filter exits at 0x19e14, and the message falls through to 0x26570 where it is swallowed |
| Blocked by `GetUpdateRect ≠ 0` | unlikely: during dragging no WM_PAINT arrives at 000500DE, so the update region is empty |
| IJRHilite not in controller list +0x70 (no Attach) | Consequence of the same suspect: Attach (view 0x19e3f) also depends on JView+0x4d0 |
| JCanvas+0x108 == 0 | unlikely: FlushBuffers checks the same field, and the scene is rendered |
| Drawing in 0x1b310 | unlikely: same machinery as hover, and hover works |

**Supporting clue (verified, though not conclusive):** During mouse moves, `HUDController::OnMessage` never posts
HUD_REFRESH itself (no `PostMessageW` from Visual+0x1f8f82 or 0x1f8fd0, i.e., ret 1032b8f88 or 1032b8fd6).
Without a view-cube widget, however, that could also happen with OnMessage running.

**Why specifically Wine (inferred, belongs to Track c):** `JGetBufferRegionLevel` requires feature bit 16
(`JRENDER_HARDWARE_BACKINGSTORE`). Under Mesa, `WGL_ARB_buffer_region` and `GL_KTX_buffer_region` are missing, see
`hud-c-controller.md` 3.3. In addition to Track (c): JView reads the features only once. At view 0x198f8 it fetches
+0x48c only as long as the value is 0. However, the RenderManager's initial value 0x0100D007 is ≠ 0. If JView reads
the features on its first message before render 0x194269 writes the final value, the value without bit 16 remains
cached forever. Anyone retrofitting bit 16 via the wrapper must therefore ensure it is set **before** the first
JView message, or JView+0x48c must be re-read.

Ruled out (verified): a message loop without idle processing (11× `WM_IDLEUPDATECMDUI` run during dragging, so
OnIdle runs), `PostThreadMessage`, drawing from a secondary thread (everything on 016c), timer resolution (the HUD
uses no timer; the timers belong to ACASM), and the `PM_QS_PAINT` filter (does not occur).

## 4. Proposal

There is no separate code change for Track (b): the mechanism is intact as long as JView+0x4d0 is set. The fix
belongs to Track (c), i.e., advertising and emulating bit 16 / buffer regions while accounting for the cache
JView+0x48c (Section 3). Beforehand, **one** relay run confirms that both symptoms break at the same spot.

## 5. The One Measurement Run (Relay user32/gdi32 Only)

Rationale: `HUDController::OnMessage` calls `GetUpdateRect(hwnd, NULL, FALSE)` on every HUD_REFRESH, from
Visual+0x1f82c6, return address **Visual+0x1f82cc**. Otherwise in the 3D window only FlushBuffers calls this function
(render+0x16571, return address render+0x16577); there it is preceded by `GetClipBox` (gdi32, render+0x163c3).

Quit Solid Edge, set filter:

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k && "$WINE" reg add 'HKCU\Software\Wine\Debug' /v RelayInclude /t REG_SZ /d 'user32.GetUpdateRect;user32.PostMessageW;user32.InvalidateRect;gdi32.GetClipBox' /f
```

Launch as in the previous run:

```bash
cd ~/solidedge && MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' WINEDEBUG_EXTRA=+relay ./mesa-test.sh zink 150
```

After loading, check `wc -l` (value A), perform two slow rectangle drags, check `wc -l` again (value B). Then
check the module bases (Visual and render may be at different addresses):

```bash
L=<Log>; grep -a "trace:loaddll" $L | grep -a -E 'Visual.dll|RENDER.DLL|view.dvx' | grep -a '^016c'
sed -n 'A,Bp' $L | grep -a '^016c' | grep -a -E 'GetUpdateRect|GetClipBox|PostMessageW\(000500de|msg=0x0000c1d6|msg=c1d6' | head -100
```

Expected return addresses for the bases in this log: OnMessage HUD_REFRESH `ret=1032b82cc`, OnMessage mouse path
`ret=1032b8fe8`, FlushBuffers `GetUpdateRect ret=1042c6577` or `GetClipBox ret=1042c63c9`.

| Finding in drag range | Meaning | Next step |
|---|---|---|
| After each `msg=c1d6` to 000500DE, **no** `GetUpdateRect(000500de,…) ret=Visual+0x1f82cc` | OnMessage is never reached: **JView+0x4d0 = 0**, same root cause as the view cube | Change from Track (c) (bit 16 / buffer region), watch cache +0x48c |
| `GetUpdateRect … ret=Visual+0x1f82cc` with `retval=00000000`, but no GL activity | OnMessage runs, but IJRHilite is not in the controller list (no Attach) or JCanvas+0x108 = 0 | Statically trace Visual 0x1f9740 (Attach) or render 0x18ff0 |
| `GetUpdateRect … ret=Visual+0x1f82cc` with `retval≠0` | Wine holds a non-empty update region on the 3D window; the HUD is intentionally skipped | Check update-region handling (BeginPaint/ValidateRect) in JView's WM_PAINT path or winemac |

Remove filter afterward:

```bash
cd ~/solidedge && source env.sh && "$WINE" reg delete 'HKCU\Software\Wine\Debug' /v RelayInclude /f
```

## Working Files

In scratchpad `<scratch>/re-b/`:
- `rwm.py` (RegisterWindowMessage calls → string and variable), `xr.py` (global variable usages),
  `addr.py` + `mods.txt` (log address → module+RVA);
- Listings: `v_26570.txt` (JView::WindowProc), `v_19740.txt` (JView pre-filter), `vis_1f8120.txt`
  (HUDController::OnMessage), `cv_5e970.txt`/`cv_5e400.txt`/`cv_5ed10.txt` (corevw HUD transient),
  `r_1a3d0.txt` (JCanvas::SendOpcode), `r_op12.txt`, `r_c0.txt`.
