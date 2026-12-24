# Selection Rectangle and View Cube – Static Analysis

As of 2026-11-01. Based exclusively on static analysis of the installed binaries
(`prefix/drive_c/Program Files/Siemens/Solid Edge 2026/Program`): exports, RTTI (`.?AV`/`.?AU`), strings, `.pdata`,
cross-references (objdump + Python with `-I`). No new run. All addresses are RVAs (image base 0x180000000 in each case).

## Summary

1. **Both the cube and the rectangle go through the same layer: the HUD ("Heads-Up Display") of the 3D window.**
   - The cube at the bottom right is the `HUDCamera` widget in `Visual.dll`. It is managed by `HUDController`, and
     `view.dvx` (`JView`) creates it.
   - The selection rectangle of the part environment is drawn by `JMSmartLocateCmd` in `partDcx.dll` as a
     **HUD transient graphic** via the `IJRenderLite` interface of `render.dll`.
   - Both are attached as scene nodes of type **0x4E** in the scene's **OVERLAY list** (`GSCENE_ENUM_OVERLAY` = 0x10).
     `render.dll` draws them in the overlay pass of `JRenderGL`.
2. **Hover highlighting does not belong to the HUD.** It goes through the hilite/backing-store path. This matches the
   observation: hover works, while both cube and rectangle are missing.
3. Several previously suspected causes are statically ruled out (Section 4).
4. **One link remains open:** whether the overlay pass is executed in our environment and whether its output reaches the
   screen. This includes the ordering relative to backing-store saving and `glCopyPixels` to FRONT, as well as the draw
   buffer.
   - Determining this statically would require disproportionate effort: `render.dll` `JRenderGL::Display` spans over
     2000 lines with virtual calls through tables.
   - Therefore, there is **no** verified code change yet. Section 5 specifies the single measurement that closes this
     link. For each possible outcome, the corresponding change is determined in advance.

## 1. View Cube

### 1.1 Identification

- **`SEClasses.dll`** contains a name table of CLSIDs. Each entry is 0x18 bytes: `{GUID 16 bytes, pointer to name}`.
  - The earlier mapping was shifted by one entry.
  - At startup, the table is registered into SE's **own class cache** via `SEClasses!JRegisterSolidEdgeClasses`
    (0x2a1b0) using `JUtil!JRegisterInprocServer(module_name, table, count)` (`JUtil!JCoCreateInstance` 0x23d70 →
    `JCoGetClassObject` → cache 0x21d10, only falling back to the registry afterward).

  | Name | CLSID | Module (from registration) |
  |---|---|---|
  | `CLSID_QuickViewCube` | `{E01D000D-2640-4C25-9772-80D62E3BDBC9}` | `vwcmds.dcx` |
  | `CLSID_QuickViewCubeOptions` | `{E01D000D-2640-4C25-9773-80D62E3BDBC9}` | `vwcmds.dcx` |
  | `CLSID_HUDController` | `{19600806-ABCD-1234-8000-080036B4D602}` | `visual.dll` |

  None of these CLSIDs appear in `prefix/system.reg` or `user.reg`. That is **not** an error: `corevw.dvx`, `view.dvx`,
  and `vwcmds.dcx` have no entries there either and still work because SE uses its own cache.
- **`VWCMDS.DCX` → class `QuickViewCube`** (RTTI, vtable 0xfe578) is a `DefineViewCommandBase` command (CMDBASE.CPP),
  i.e., the command for the status bar and ribbon. It is **not** the cube in the graphics window.
- **The cube in the window** is internally called "CommonViewTool" or "QVC".
  - Settings: `sprfhlp.dll!JSecPrefsCommonViewTool` (`PrefSets\Options-CommonViewTool`: Show, Size, Position,
    Color, Opacity, Transparent, Triad).
  - In the prefix (`user.reg`, section `PrefSets\Options-CommonViewTool`), **Show=1**, Size=0x80, Position=2,
    Triad=1, Transparent=1, Opacity=0x7f are set.
  - It is drawn by `Visual.dll` `HUDCamera`: RTTI `.?AUHUDCamera@@`, vtables 0x67a7c0 and 0x67a810 (IJGraphic,
    offset 0x48), and `.?AVXIHUDCamera@HUDCamera@@` 0x67a710.

### 1.2 Creation (view.dvx, `JView`)

- **Constructor** (function 0xf9a0): embeds a `HUDMemberGraphic` along with `HUDClient` at JView+0x4a0 (0xfa96) and
  `JSecPrefsCommonViewTool` at JView+0x4e0 (0xfae4).
- **Load settings** (function 0x1dad0):
  - 0x1de7e–0x1defb reads Show, Size, Triad, Color, Opacity, Position, and Transparent into JView+0x630…0x650.
  - 0x1df35 constructs the widget flags JView+0x644: bit 31 = hidden (Show=0), bit 0 = no triad, bit 1 = not
    transparent.
  - Debug values `QVC_COLOR_AQUA`, `QVC_SIZE_TINY`, and `QVC_DEBUG_LEVEL` are only read when a debug switch is set.
- **Acquire HUD controller** (function 0x19740, 0x19b0b–0x19c0a). It is only acquired if **all** of the following
  conditions hold:
  - JView+0x90 ≠ 0, JView+0x4d8 = 0, view type ≠ 4, JView+0x498 = 0x80070490 (not yet attempted),
    JView+0x4d0 = 0, and capabilities JView+0x48c ≠ 0;
  - **`Visual!JGetBufferRegionLevel(capabilities) > 1`** (0x19b64). According to `Visual.dll` 0x44c680, this returns 2
    only with capability **bit 16** (`JRENDER_HARDWARE_BACKINGSTORE`) and `DEBUG\ENABLE_BUFFER_REGIONS` (default 1).
  - Afterward: `QueryInterface` on JView+0x78 (= `JCoreView`, corevw.dvx) for `{…-8000}` → JView+0x4d0.
  - The capabilities come from JView+0xe8 via vtable+0x30 (0x19905). According to the renderer dump, the 3D window has
    bit 16, so the condition should be met. However, it is not directly verified that JView+0x48c holds this exact value.
- **JCoreView QueryInterface** (corevw.dvx 0x1a2e7–0x1a375): creates the controller on the first call via
  `JCoCreateInstance(CLSID_HUDController)` and stores it at +0x4408. The HRESULT is stored at +0x4400.
- **Create and configure widget** (view.dvx 0x19c43–0x19cba and 0x1e0fa–0x1e35a):
  - IHUDController vtable+0x68 looks up the widget by CLSID `{…-8002}`, vtable+0x58 creates it if Show ≠ 0.
  - Then size (+0x30), opacity (+0x60), flags (+0x20), position (+0x50), and three colors (+0x80) are set.
- **Attach to the scene:** The HUDController registers with graphic type **0x4E** at the view's graphic owner
  (Visual 0x1f9b68, vtable+0x98 with `edx=0x4E`). `render.dll` sorts 0x4E nodes into scene list GScene+0x4000
  (0xe4875–0xe488f). This list is **`GSCENE_ENUM_OVERLAY` (0x10)**: Visual `GScene::Begin` 0x1038a0 maps 0x10 to
  +0x4000.

### 1.3 Drawing

```
render.dll  JRenderGL (e.g., 0xe5430): GScene passes 0xdb520(…, 0x3 PRIMARY|TRANSLUCENT),
            then 0xdb520(…, 0x10 OVERLAY), then 0xdb520(…, 0x20)          [also 0xe21c0, 0xe6490 with 0x10]
render.dll  0xdb520 node loop: type 0x4E → 0xd9470 (0xdc9d1–0xdc9fe)
render.dll  0xd9470 ("JRenderGL::Display", JRGL.CPP): ctx+0x224 |= 0x80000000 (+bit 0/1), JRC vtable+0x368(4,4),
            node→IJGraphic::Display(ctx) (vtable+0x28), JRC vtable+0x368(0,4)
Visual.dll  HUDController::Display 0x1f7d30: requires QI ctx+0x198 → {6EE587BC-44F8-11CE-…}; iterates over all
            widgets, QI {…-8001} and IJGraphic {FB690900-…}, calls their Display (+0x28)
Visual.dll  HUDCamera::Display 0x1e05e0 (approx. 4500 lines)
```

`HUDCamera::Display` draws using **immediate-mode OpenGL** into the currently active context and draw buffer:
glViewport/glScissor to the corner, glBegin/glVertex3f(v), lighting, material, glColor, and glBlendFunc. That is around
150 GL calls via Visual's lazy-bound GL table (resolver 0xeebb0: first `GetProcAddress(opengl32)`, otherwise
`wglGetProcAddress`, otherwise the import; core functions are therefore always found). There is no GDI, no D2D, and no
`glClear`.

Conditions in `HUDCamera::Display`:
- Field this−0x34 ≥ 0 (0x1e067b). Presumably the widget flags word into which +0x20 writes bit 31 "hidden";
  this is not individually verified;
- ctx ≠ 0 and `(ctx+0x224 & 0xF00) == 0` (0x1e068e);
- `JGetRuntimePreference(3, 0x08000000) == 0` (0x1e06af). That bit is the debug switch "NORMALMAP"
  (Visual 0x43d2aa, `JToggleRuntimePreference`), off by default;
- `QueryInterface` on ctx+0x198 for `{6EE587BC-…}` succeeds (0x1da3e0);
- Helper function `0x45ce50(ctx, widget_id this−4)` ≠ −1 (0x1e06e1). Its exact meaning has not been resolved.

`ENABLE_HUD` (Visual 0x1742c8, default 0) only sets runtime bit 3/0x8000. This is never queried anywhere, so it is
**not** a switch for the cube or rectangle.

### 1.4 Where It Can Fail for Us

| Point | Assessment |
|---|---|
| Missing registry CLSIDs | **ruled out** (SE's own class cache, see 1.1) |
| Show setting | **ruled out** (Show=1 in prefix) |
| `ENABLE_HUD` | **ruled out** (never queried) |
| JView condition `JGetBufferRegionLevel > 1` (view 0x19b64) | likely met (bit 16 per dump); not directly verified on JView value |
| Overlay pass not executed or not visible | **open**, main candidate, shared with the rectangle |

## 2. Selection Rectangle

Part environment, "Select" command = `JMSmartLocateCmd` (partDcx.dll, CJMSMLOC.CPP, RTTI 0xb32550).
`JMSmartLocateCmd` inherits from `HUDGraphic` at +0x458 (vtable 0xb32ab0) and creates a `HUDClient` in constructor
0x401f20.

### 2.1 Flow from Mouse Click

1. **`JMSmartLocateCmd::OnLButtonDown`** (0x412560):
   - stores the point in +0x468 and +0x470 (rectangle corners);
   - reads `GetKeyState(VK_MENU)` (0x4133c9): with Alt it becomes a lasso (+0x1e21=1);
   - checks `GetCapture()` and calls `SetCapture(view_window)` (0x4133eb–0x41340c).
   - With Alt/Option this is a different mode. On Mac, left Option ≠ Alt (`LeftOptionIsAlt=n`), so that does not
     interfere.
2. **`OnMouseMove`** (0x414670): stores the current point in +0x470. When the rectangle is active (state 3/4), the point
   is clamped to the window rectangle (`GetWindowRect`).
3. **`JMSmartLocateCmd::LocateMouseMove`** (0x40fac0). **This is where the rectangle starts** (0x40fb3f–0x40fbd6).
   Conditions:
   - `wParam & MK_LBUTTON` (from the message, **no** `GetAsyncKeyState`);
   - selection mode +0x1328 ∈ {0, 3};
   - state +0x4b8 = 0, start point valid, same window;
   - **Manhattan distance |dx|+|dy| > 5 pixels** (0x40fba9).

   Then state +0x4b8 is set to **3** and `0x416280` is called. That is a `QueryInterface` on the view for IHUDTransient
   `{…-8005}` and `->Add(this+0x458)`.
   - JView's `QueryInterface` forwards `{…-8005}` to JCoreView (view 0x20e64 → 0x215a4).
   - JCoreView forwards to the HUDController container `{…-8006}` and posts `HUD_REFRESH` (corevw
     0x5e970–0x5eae4: `PeekMessage`, then `PostMessage`).
4. **Drawing:** `HUDGraphic::Draw` of JMSmartLocateCmd (vtable+0x28 → **0x407bb0**):
   - `QueryInterface` on the view for `{…-8005}`, then "is registered" (+0x20) ≠ 0;
   - state +0x4b8 == 3;
   - `QueryInterface` on ctx+0x198 for **IJRenderLite** `{600DF00D-2014-1960-0806-0800369B4102}`;
   - `Begin` (+0x18), set color from preferences (+0xee4/+0xee8/+0xeec, alpha +0x1b04; option +0x8f0:
     inside / overlapping / directional, x2<x1 = crossing), fill (+0x30) or outline (+0x28),
     **DrawRect** (+0x40) over (x1,y1)-(x2,y2) from +0x468…+0x474, `End` (+0x20).
5. **IJRenderLite** is `render.dll` `JRenderManager`+0x310 (vtable 0x1f4ed0, constructor 0x17a0db).
   - `QueryInterface` (0x1859b5) returns it only when `ENABLE_RENDER_LITE` = 1 (default 1, 0x105a0) and
     `ENABLE_PROXY_WRAPPER` = 0 (default 0, 0x105d0).
   - `Begin` (0xafe20) allocates a stack (0x3a0 bytes) and retrieves camera and viewport. Drawing is batched at `End` or
     in the overlay pass.

The drawing routines `JRubberBand`/`JRubberBandBase` (Displst.dll, CMDSPT2D.DLL, i2d.dcx, dtldcx.dcx) and
`render.dll` `RUBBERBAND`/`FAST_RUBBERBAND`/`DISABLE_FAST_RUBBERBAND` belong to the **2D environments** (drafting,
sketch). `partDcx.dll` has no `JRubberBand`. Thus, the `DISABLE_FAST_RUBBERBAND` switch does not affect the 3D
rectangle.

A third HUD rectangle exists in `JView` itself (view 0x2535f–0x2565d: zoom window with X key). It works the same way via
`HUDMemberGraphic`, IHUDTransient, and IJRenderLite (view 0x17890).

### 2.2 Where It Can Fail for Us

| Point | Assessment |
|---|---|
| Rectangle start (MK_LBUTTON, > 5 px, `SetCapture`) | very likely met: box selection takes effect after releasing the mouse, so the state is set. Whether every intermediate step runs is not verified |
| `GetAsyncKeyState` | **not** used here |
| IJRenderLite available | default switches allow it (see 2.1, item 5) |
| Overlay pass not executed or not visible | **open**, same candidate as for the cube |

## 3. Incidental Finding `render.dll`+0x575fc (`SetROP2`)

Function 0x57520 resets the drawing mode: via the GL table `glLogicOp(GL_COPY 0x1503)` and
`glDisable(GL_COLOR_LOGIC_OP 0xBF2)` as well as `SetROP2(hdc, R2_COPYPEN)`. This is **not** GDI drawing into the 3D
window. The earlier hypothesis "GDI overlay is overwritten by Zink output" does not apply to this site.

## 4. Statically Ruled Out

- Missing COM registration (HUDController and QuickViewCube are in the SE class cache).
- "Cube off" setting (Show=1).
- Debug switches `ENABLE_HUD`, `NORMALMAP`, and `DISABLE_FAST_RUBBERBAND` (no effect on these paths or default values
  already match).
- A check path via `GetAsyncKeyState` for the rectangle.
- GDI, D2D, and layered-window overlays for cube and rectangle: HUDCamera uses only GL, the rectangle only IJRenderLite.

## 5. Overlay Pass, Open Link, and the Single Confirmation Run

### 5.1 What Is Established About the Overlay Pass

`render.dll` 0xe5430, end of the JRenderGL frame (up to "JRenderGL::EndDisplay" 0xe60db):

- **0xe5713:** The entire block runs only when JRenderGL+0x3370 = 0 ("end already running" flag).
- **0xe5728–0xe578a:** First comes the main pass `GScene::Begin(0x3f)`. It runs either via cache path 0xd5190 or via
  0xdb520 with PRIMARY|TRANSLUCENT (0x3) when +0x3b20 = 0 and +0x4268 = 0.
- **0xe5799–0xe57e0:** Next is the overlay pass. It runs **only when +0x3b2c = 0 and the overlay list GScene+0x4000 is
  non-empty**. Then `Begin(0x10)`, 0xdb520(…, 0x10), and for type 0x4E 0xd9470 (HUD). +0x3b2c serves as a guard during
  the pass.
- **0xe57e7–0xe5816:** Then list 0x20.
- Only after that do the shadow/edge passes and the end log follow. Starting at 0xe6216, if render flag 0x10000000 is
  set, a buffer copy with SRCCOPY 0xCC0020 (source 0x400, destination 0x404) occurs.

Thus, the overlay is drawn **in the same frame after the scene and into the same draw buffer**. Whether it then makes
it into the backing store or to FRONT depends on whether the main path comes from this end path or from a later region
restore. This is not decided statically: the load log shows Blit BACK→FBO, `glDrawBuffer(FRONT)`, `glCopyPixels`,
`glFinish`, but without caller attribution.

### 5.2 Why a Run Is Needed

For both features, the same question remains, and it can only be answered at runtime: **Does `HUDCamera::Display` or
the rectangle's IJRenderLite output run, and into which buffer, relative to the last `glCopyPixels` to FRONT?**
Everything before this is established or ruled out. Without this answer, any change would be guesswork.

### 5.3 Prepared Wrapper (Logging Only)

`opengl-wrapper/out/opengl32.dll`, SHA256 `8240f33d…0128`:
- New feature is **caller attribution**: every new call site of glBegin, glDrawBuffer, glCopyPixels, and
  glBlitFramebuffer is logged once as `module+RVA` with the current draw buffer
  (`Aufrufer glBegin: Visual.dll+0x1e1086 (Zeichenpuffer BACK)`).
- In the `Aktivität/s:` time series, there are now `glBegin aus HUDCamera` (Visual RVA 0x1e05e0–0x1e6300) and
  `davon in FRONT`.

### 5.4 The Single Run

Quit Solid Edge first. The relay filter does not interfere because without `+relay` no relay output is produced.

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k
```

```bash
cd ~/solidedge && MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' ./mesa-test.sh zink 150
```

Procedure:
1. After loading, run `wc -l` on the log (value A).
2. The user slowly drags a rectangle twice (about 3 seconds each).
3. Run `wc -l` again (value B).

Analysis:

```bash
L=~/solidedge/logs/mesa-zink-mesa-22.0.3-p.log; grep -a -E "Aufrufer|Aktivität/s" $L | head -200
```

### 5.5 Decision and Resulting Change

| Finding | Meaning | Targeted Change |
|---|---|---|
| **No** `Aufrufer glBegin: Visual.dll+0x1e0…–0x1e6…`, `glBegin aus HUDCamera` stays 0 | The overlay is not drawn: lock +0x3370/+0x3b2c, overlay list empty, or HUDController not attached | no graphics change; continue statically at view 0x19b0b (JView+0x48c) or render +0x3b2c |
| HUDCamera draws into **BACK**, followed by no new `glCopyPixels` to FRONT in the same tick | Overlay ends up only in the back buffer; the main path outputs from the backing store | Wrapper: after overlay drawing in BACK, output BACK→FRONT on the next `glFinish` (one function, behind a switch) |
| HUDCamera draws into **FRONT** (`davon in FRONT` > 0) and stays invisible with `MEMDC_GL_FRONT_FLUSH=1` | Mesa 22.0.3's front-buffer output via GDI drops it | Mesa side: force `stw_st_framebuffer_flush_front` (patch in `mesa-22.0.3-p`) |
| For the rectangle: new `Aufrufer` sites from `render.dll` appear only during dragging | The rectangle is drawn; buffer as above | same line as for the cube |

## 6. After the Decision Run (DLL 8240f33d): Case 1

Coordinator's finding: There is **no** glBegin from HUDCamera, neither during loading nor during dragging. During
dragging there are **no** GL calls at all. The log shows only 9 callers, all during loading: Visual 0x3c40ff, 0x3dc82c,
0x497fd9, 0x3dc951, 0x3dca49, 0x39b112, Blit 0x20ec15, as well as `glDrawBuffer(FRONT)` 0x3859bc and `glCopyPixels`
0x3859dc.

### 6.1 Conclusions (Established)

- **The scene itself draws without glBegin.** It uses VBOs and arrays, which is why there is no glBegin caller. If
  HUDCamera ran, at least one `Aufrufer glBegin: Visual.dll+0x1e…` would have to appear.
- **Cube:** HUDCamera was not drawn in the loading-phase frames either. Those frames were output completely: Blit,
  `glDrawBuffer(FRONT)`, `glCopyPixels`, and `glFinish` are all visible. Thus, the cube is missing **not** because of
  output, but because the HUD node **does not appear in the overlay pass**. Possible reasons:
  - The overlay list GScene+0x4000 is empty;
  - lock +0x3b2c is set;
  - or HUDController is not attached / its widget is not created.
- **Rectangle:** No frame is drawn at all during dragging. Thus, redrawing is either not triggered or not executed.

### 6.2 How the HUD Triggers Redrawing (Statically Established)

- Registration `partDcx 0x416280` goes via `IJView::QueryInterface({…-8005})` → view 0x20e64 → 0x215a4 to JCoreView
  (JView+0x78).
- **corevw 0x5e970** is IHUDTransient::Add. It works in this order:
  1. Gets the HUDController (+0x4408) and **creates it if needed** (QueryInterface on itself `{…-8000}` →
     0x1a31c → `JCoCreateInstance(CLSID_HUDController)`, HRESULT at +0x4400).
  2. Gets the transient container `{…-8006}` and calls `Add` (+0x10).
  3. Checks `PeekMessageW(hwnd=+0x1e40, HUD_REFRESH)` and, if no such message is queued, calls
     **`PostMessageW(hwnd, HUD_REFRESH, 0, 0)`** (0x5eae4).
- **HUD_REFRESH is a registered window message** (`RegisterWindowMessageW(L"HUD_REFRESH")`, registered separately in each
  module).
  - JView::WindowProc (view 0x26570) **swallows** it: message == view variable 0x1800803e8 → 0x26603, no broadcast to
    commands, no drawing.
  - Visual `JDisplayWindowProc` only posts it itself (0x44839e, 0x44ec36, 0x45c98a, 0x45ce2b,
    JProcessKeyin 0x4968e2).
  - It is actually processed only when **flushing the canvas**: `render.dll` **`JCanvas::FlushBuffers`**
    0x15800 (vtable `.?AVJCanvas@@` slot 0x180) or **`JCanvasDBS::FlushBuffers`** 0x2cf40 (slot 0x1b0) remove pending
    HUD_REFRESH messages with `PeekMessageW(PM_REMOVE)` (0x15aab, 0x2cfce) and then draw.
  - HUD_REFRESH is therefore only a wake-up/flag mechanism. Drawing happens via FlushBuffers. Who calls FlushBuffers has
    not yet been found statically: virtual call via the Canvas vtable.
- During dragging, `OnMouseMove` (partDcx 0x414670) only reports new coordinates (+0x470). Then follow `GetWindowRect`
  (0x4146f1, only in rectangle state 3/4) and `KillTimer` (in `LocateMouseMove`). No separate draw request per move is
  visible. Redrawing depends on the HUD_REFRESH / FlushBuffers mechanism.

### 6.3 Answers to (a), (b), and (c)

- **(a)** For the rectangle, the overlay pass is not triggered; no frame is produced at all. For the cube, the node is
  missing even in frames that are actually drawn. **Common candidate:** HUDController fails to be created;
  `JCoCreateInstance(CLSID_HUDController)` in corevw 0x1a364 fails. Then:
  - `Add` does not post HUD_REFRESH (corevw 0x5ea2a: controller null → no Add, no Post);
  - there is no overlay node, hence no cube;
  - FlushBuffers has no trigger, hence no frame during dragging.

  This is **hypothesized**, not established. The SE registration "visual.dll" is established; whether creation succeeds
  is not.
- **(b)** `PostMessageW` with the registered message HUD_REFRESH, no timer, no `InvalidateRect`. Posted to window
  JCoreView+0x1e40. A threading issue (`wglMakeCurrent` across threads) is not visible statically: FlushBuffers only
  reads `GLcontext::wglGetCurrentContext` (render 0x15a5b) and logs `JDebugBuffers`. This can only be checked once it
  is clear whether FlushBuffers runs at all.
- **(c)** The `glLogicOp` calls in the loading phase are `glLogicOp(GL_COPY 0x1503)` + `glDisable(GL_COLOR_LOGIC_OP)`,
  i.e., mode reset (render 0x57520 and further sites). No `glGetError` and no capability check follows. This is unrelated
  to the HUD.

### 6.4 Incidental Finding: Many DXVK Devices

The running Edge.exe (inspected via `sample`) has **2057 threads**, of which **204** are `dxvk-submit` plus one
`dxvk-queue`/`dxvk-cs`/`dxvk-shader` set each. So there are around 200 D3D11 devices, presumably one newly created
device per D2D draw operation (d2d1 over DXVK). This is not a rendering bug, but a leak of resources and threads. Check
separately.

### 6.5 The Single Run (Relay user32 Only, No KERNEL32)

It decides between "HUD_REFRESH is posted when the rectangle starts" (then the FlushBuffers trigger is missing) and "it
is never posted" (then HUDController creation or transient registration fails).

Quit Solid Edge and set the relay filter:

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k && "$WINE" reg add 'HKCU\Software\Wine\Debug' /v RelayInclude /t REG_SZ /d 'user32.RegisterWindowMessageW;user32.PostMessageW;user32.SetCapture;user32.ReleaseCapture;user32.GetWindowRect;user32.KillTimer;user32.SetTimer;user32.InvalidateRect;user32.RedrawWindow;user32.UpdateWindow' /f
```

Start:

```bash
cd ~/solidedge && MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' WINEDEBUG_EXTRA=+relay ./mesa-test.sh zink 150
```

Procedure:
1. After loading, run `wc -l` on the log (value A).
2. Two slow rectangle drags.
3. Run `wc -l` again (value B).

Analysis:
1. Determine the value of HUD_REFRESH:
   `grep -a -A1 'RegisterWindowMessageW(.*HUD_REFRESH' LOG | grep -a Ret | head -3`
   The return value `retval=0000Cxxx` is the message number; it is constant per process.
2. In range A..B: `grep -a -E 'Call user32\.(PostMessageW|SetCapture|ReleaseCapture|GetWindowRect|SetTimer|InvalidateRect)|Aktivität|Aufrufer' | head -200`

Decision:

| Finding | Meaning | Targeted Change or Next Step |
|---|---|---|
| `GetWindowRect` during dragging (rectangle state reached), **no** `PostMessageW(…, <HUD_REFRESH>, …)` | Transient registration or HUDController creation fails (corevw 0x1a364 / 0x5ea2a) | static: check `Visual!DllGetClassObject` 0x506f59 → HUDController constructor 0x1f73a0 for Wine-dependent calls |
| `PostMessageW(…, <HUD_REFRESH>, …)` present, no `Aktivität` afterward | The message is queued, FlushBuffers does not run | static: find callers of Canvas vtable+0x180/+0x1b0 (idle loop or message loop) |
| no `GetWindowRect` during dragging | Rectangle state is never reached (> 5 px motion or `MK_LBUTTON` does not arrive) | check mouse messages from winemac |

Remove relay filter afterward:

```bash
cd ~/solidedge && source env.sh && "$WINE" reg delete 'HKCU\Software\Wine\Debug' /v RelayInclude /f
```

## 7. Track (a): Why the Overlay Pass Never Runs

Division of work: Track (b), the refresh trigger, is in `docs/hud-b-refresh.md`; track (c), `glLogicOp`, is in
`docs/hud-c-logicop.md`. This section covers only (a).

### 7.1 Established Chain, Back to Front

1. **Overlay pass** (render 0xe5799–0xe57e0): runs only when `GScene+0x4000` (OVERLAY list) is non-empty
   (`size()` 0xe57a9, jump to 0xe57e7 if 0) and lock +0x3b2c = 0.
   - +0x3b2c is set to 1 immediately before the pass (0xe57b4) and reset to r14 afterward (0xe57e0).
     It is a **reentrancy guard**, not a permanent lock. That r14 is 0 here is inferred; the same register value resets
     +0x37fc.
2. **The list only receives HUD nodes (type 0x4E) via `IHUDController::Attach`.**
   - Visual vtable `XIHUDController` slot 7 (+0x38) = 0x1f9ca0 → 0x1f9740.
   - 0x1f9740 traverses the view: QI `{85261840-…}` → +0x78 → +0x68(1) → +0x18 → +0x38 → QI `{CB038050-…}` →
     QI `{FF156300-…}` → QI `{6EE587BC-…}`.
   - At the end is `->vtable+0x98(0x4E, IJGraphic {F073D730-…})` (0x1f9b68). Only there is the overlay node created.
3. **Attach is called at only one site: view.dvx 0x19e3f** (in JView function 0x19740). Conditions:
   - JView+0x4d0 (controller) ≠ 0;
   - JView+0x490 = 0 and +0x4d8 = 0;
   - view type (local −0x38) ≠ 4.
   - The result (cookie) is stored in JView+0x490.
4. **JView+0x4d0 is only set at view 0x19b0b–0x19c0a.** Conditions: JView+0x90 ≠ 0, +0x4d8 = 0, type ≠ 4,
   +0x498 = 0x80070490, +0x4d0 = 0, capabilities +0x48c ≠ 0, and **`JGetBufferRegionLevel(JView+0x48c) > 1`** (0x19b64).
5. **JView+0x48c** is populated (corrected in 7.6: on every call as long as it is 0) (0x198f8–0x19918, only while 0)
   and never again afterward (the only write sites are constructor 0xfa6b and this one).
   - Source: JView+0xe8 → `JCoreView::IJRenderSetupImp::GetSupportedFeatures` (corevw 0x5b100, IRENDSTP.CPP).
   - That is `render.dll` `JRenderManager::CIJRenderSetupImp` slot 6 = 0x192da0: `*out = this->+0xce8`.
   - +0xce8 receives its final value only in `InitializeRenderer`. The module call at 0x193de1 gets `&+0xce8` as output;
     afterward at 0x193e4b `|= 0x20` may follow.
6. **Counterpart for the rectangle:** IHUDTransient via JCoreView (corevw 0x5e970) creates the controller if needed
   (0x1a364), but does **not** call Attach. Without JView's Attach there is no 0x4E node. Then no overlay pass runs for
   the rectangle either, even if a redraw occurred.

### 7.2 Conclusion

Both cube and rectangle are missing because `IHUDController::Attach` (view 0x19e3f) does not take place. This fits all
observations: even the fully drawn frames of the loading phase contain no HUDCamera glBegin.

Statically, the following causes are possible (hypothesized, ordered by likelihood):
- **(i)** JView+0x48c lacks bit 16. The capabilities are cached once on the first pass through 0x19740; if +0xce8 does
  not yet have its final value or lacks bit 16, the HUD condition is permanently false.
- **(ii)** View type = 4.
- **(iii)** One of the QIs in Attach (0x1f9740) fails.

Bit 16 is present in the final value according to the renderer dump. Whether JView has this exact value is not
established.

### 7.3 Single Confirmation Run with Built-In Targeted Change

`opengl-wrapper/out/opengl32.dll`, SHA256 `29f56554…d258`, has a new switch **`MEMDC_GL_HUD_BRL`**:
- `log`: On the first `wglMakeCurrent`, `Visual!JGetBufferRegionLevel` (export) is replaced by an equivalent
  reimplementation (logic from Visual 0x44c680, `ENABLE_BUFFER_REGIONS` via Visual's `JGetDebugBOOL`). The
  reimplementation logs capabilities, result, and caller. The HUD call is `view.dvx+0x19b6a` and is always logged.
- `force`: same as `log`, but returns at least 2 **only for the call from view.dvx+0x19b6a**. **This is the targeted
  change for cause (i).**

The run (quit Solid Edge first):

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k
```

```bash
cd ~/solidedge && MEMDC_GL_HUD_BRL=force MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' ./mesa-test.sh zink 150
```

Procedure: inspect the image (cube at bottom right?), then drag a rectangle. Analysis:

```bash
grep -a -E "HUD-Bedingung|JGetBufferRegionLevel|HUDCamera|Aktivität" ~/solidedge/logs/mesa-zink-mesa-22.0.3-p.log | head -60
```

| Finding | Meaning |
|---|---|
| `… = 0` or `= 1, Aufrufer view.dvx+0x19b6a → HUD-Bedingung, erzwungen 2`, then `glBegin aus HUDCamera` > 0 or cube visible | **Cause (i) confirmed**, the change works. The logged capabilities show which bit is missing; next clarify why (timing or capabilities from InitializeRenderer) |
| `= 2 … → HUD-Bedingung` (not forced) and still no HUDCamera | The condition is met; cause (ii) or (iii). Continue statically at 0x19e09 (type) or 0x1f9740 |
| no line with `view.dvx+0x19b6a` | 0x19740 never reaches the condition because an earlier check triggers (+0x90, +0x4d8, type = 4, +0x498). Continue statically at 0x19b0b |
| line `HUD-Bedingung … ersetzt` missing | The replacement was not installed (Visual.dll not loaded at `wglMakeCurrent`): wrapper bug, report to me |

### 7.4 Result of the `force` Run (DLL 29f56554) and Next Step

- The replacement is installed. `JGetBufferRegionLevel(0x1011d23)` = 2, but only calls from `render.dll`
  (+0x1344c, +0x18775, +0x40ba5, +0x40bb3), **never from view.dvx+0x19b6a**. No cube is visible.
- Capabilities 0x1011d23 contain bit 16. **Cause (i) is refuted.** The `JGetBufferRegionLevel` check is never reached.

All checks in JView vfunc+0x80 = view 0x19740 (vtable 0x5ee18, slot 16) **before** 0x19b64:

| Site | Check | Origin of the field |
|---|---|---|
| 0x1982c | `0xb7e0(this, 0)` ≠ NULL (JView in global view table 0x180086538) | view registration |
| 0x1983a | JView+0x4d8 = 0 | set to 1 at 0x19e30 after HUD attach |
| 0x19849 | JView+0x1d8 = 0 | not yet resolved |
| 0x19b0b | JView+0x90 ≠ 0 | view interface (QI in 0x16bxx) |
| 0x19b1a | JView+0x4d8 = 0 | as above |
| 0x19b29 | **view type ≠ 4** | `(+0x90)->vtable+0x48(&type, &unk)` at 0x19956 |
| 0x19b33 | JView+0x498 = 0x80070490 | constructor 0xfa79; becomes 0 once controller is acquired |
| 0x19b45 | JView+0x4d0 = 0 | controller |
| 0x19b54 | JView+0x48c ≠ 0 | once from `GetSupportedFeatures` (0x198f8) |

Type = 4 branches at 0x19d63 into a separate path: it calls vtable+0x80 on another object (0x19dfb) and **never**
attaches a HUD. The suspicion that type = 4 is the cause is hypothesized, not established.

### 7.5 One Run: JView Fields at Runtime

`opengl-wrapper/out/opengl32.dll`, SHA256 `ed5af690…858a`, has a new switch **`MEMDC_GL_HUD_VIEW=1`**:
- It replaces the entry in the JView vtable (view.dvx RVA 0x5ee18+0x80, only if it points to 0x19740) with a stub.
  The stub saves rcx, rdx, r8, and r9, logs, and then jumps to the original.
- It logs per call (only on change) `+90`, `art` (via the same vtable+0x48 call as the original),
  `+1d8`, `+4d8`, `+498`, `+4d0`, `+48c`, `+490`, and `show`.
- If no `JView vfunc+0x80 … #` line appears at all, 0x19740 is never called.

Quit Solid Edge:

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k
```

Start:

```bash
cd ~/solidedge && MEMDC_GL_HUD_VIEW=1 MEMDC_GL_HUD_BRL=log MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' ./mesa-test.sh zink 150
```

Procedure: load, move mouse once over the 3D view, drag a rectangle. Analysis:

```bash
grep -a -E "JView|HUD-Bedingung|vtable passt" ~/solidedge/logs/mesa-zink-mesa-22.0.3-p.log | head -40
```

| Finding | Meaning, next step |
|---|---|
| `art=4` | The view reports type 4, the HUD branch is skipped. Statically clarify what type 4 means and where it comes from (`(+0x90)->vtable+0x48`) |
| `+1d8≠0` or `+4d8≠0` before any attach | This field blocks it. Statically check write sites |
| `+90=0` | The view interface is missing (QI at 0x16bxx fails) |
| `+498` ≠ 0x80070490 and `+4d0=0` | An earlier attempt overwrote the HRESULT, so no retry |
| no `JView vfunc+0x80` line, but "wird protokolliert" is in the log | 0x19740 is not called. The trigger is missing; that would be track (b) |
| crash shortly after "wird protokolliert" | The stub or the extra vtable+0x48 call is incompatible. Retry without type, report to me |

### 7.6 JView Fields Finding (DLL ed5af690) and Targeted Change

Measurement (coordinator):
- The 3D JView `46047B08` has `+90=490D0148 art=0 +1d8=0 +4d8=0 +498=0x80070490 +4d0=0 +48c=0`, unchanged up to #24.
- **The check at 0x19b54 (`+0x48c ≠ 0`) fails.** Therefore `JGetBufferRegionLevel` is never called, no controller is
  acquired, no Attach is executed, and there is neither a cube nor a rectangle overlay.

Correction to 7.1, item 5 (established, view 0x198f8–0x19915): +0x48c is **not** read once, but **re-read on every call
as long as it is 0**: `(+0xe8)->vtable+0x30(&+0x48c)`. Because it stays 0 through #24, this call permanently returns 0 or
fails. So it is not a timing issue.

Call chain:
- JView+0xe8 = `JCoreView`+0x90 (`IJRenderSetupImp`, corevw 0x0d223; QI `{9064842A-…}` at corevw 0x1a982).
- `GetSupportedFeatures` (corevw 0x5b100) retrieves a render setup via `this−0x88` → QI `{85261840-…}` → vtable+0x18(1, &x)
  → QI `{9064842A-…}` → vtable+0x30.
- In `render.dll`, this ends up in `JRenderProxy` (vtable `IJRenderSetupProxy`, slot 6 = 0x17e5f0, forwards) or
  `JRenderManager::CIJRenderSetupImp` slot 6 = 0x192da0: `*out = this->+0xce8`.
- `render.dll` itself passes capabilities 0x1011d23 to `JGetBufferRegionLevel`. Where these originate (JRC+0x3c per
  README) and why +0xce8 or the object selected by vtable+0x18(1) returns 0 is not conclusively established statically.
- Hypothesized: vtable+0x18(1) returns a different or uninitialized render setup, or `InitializeRenderer` does not write
  the capabilities to +0xce8 under Wine. Module call 0x193de1 receives `&+0xce8`; if the module does not write on the
  Zink path, it stays 0.

**Targeted change `MEMDC_GL_HUD_VIEW=fix`** (DLL `fc46d33f…1e17`). In the existing hook before JView vfunc+0x80, only
when +0x90 is set and +0x48c = 0:
1. **Same call as the original:** `(+0xe8)->vtable+0x30(&val)`. If it returns a value ≠ 0, that value is written.
   HRESULT and value are logged, which also clarifies the reason.
2. **Otherwise** the capabilities that `render.dll` itself most recently passed to `JGetBufferRegionLevel` (with bit 16),
   collected by the `JGetBufferRegionLevel` replacement. With `fix`, it is automatically active in `log` mode, so it is
   equivalent. The value is not hardcoded, but taken from the renderer at runtime.

Afterward the original continues unchanged: `JGetBufferRegionLevel` > 1 → controller → widget → Attach (0x19e3f) →
0x4E node in the overlay list.

Quit Solid Edge:

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k
```

Start:

```bash
cd ~/solidedge && MEMDC_GL_HUD_VIEW=fix MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' ./mesa-test.sh zink 150
```

Analysis:

```bash
grep -a -E "fix|JView|HUD-Bedingung|HUDCamera|Aktivität" ~/solidedge/logs/mesa-zink-mesa-22.0.3-p.log | head -60
```

Expected:
1. `fix: GetSupportedFeatures(...) → hr …, Merkmale 0` (that is the reason), then `+0x48c ← 0x1011d23`;
2. `JGetBufferRegionLevel(0x1011d23) = 2, Aufrufer view.dvx+0x19b6a → HUD-Bedingung`;
3. a JView line with `+4d0≠0`, `+490≠0`, `+4d8=1`;
4. `glBegin aus HUDCamera` > 0 and the cube in the window screenshot.

Additionally for the rectangle: `Aktivität` lines appear during dragging. If they are missing despite Attach, the
remaining problem is in the trigger (track b).

### 7.7 Root Cause Found: Wine Semantics of `CRITICAL_SECTION.LockCount` in view.dvx

**Control flow from 0x19740 to 0x19b64 (complete, established).** Before the HUD check there are only these returns:

| Site | Condition | Jump target |
|---|---|---|
| 0x1981d | TLS init guard | 0x1bf5c, returns |
| **0x19834** | **`0xb7e0(this,0)` == NULL** | 0x1be62 = `return 0` |
| 0x19843 | +0x4d8 ≠ 0 | 0x1be62 |
| 0x19852 | +0x1d8 ≠ 0 | 0x1be62 |
| 0x198d4 | QI `{…e588}` on +0x90 fails with anything other than E_NOINTERFACE | 0x1bed1 (error) |
| 0x199f5 | QI `{…ead8}` fails likewise | 0x1bfb2 (error) |

All later jumps (0x19b14–0x19b6d) only go to 0x19d43, not out of the function. The `fix` run populated +0x48c; the
original itself never did. Thus the original never reached 0x198f8. With +0x4d8 = +0x1d8 = 0, only **0x19834** remains.

**What `0xb7e0(this, mode)` does (view.dvx 0xb7e0, established):**
- It is the table of live views: `std::set<JView*>` at 0x180086538, protected by lock object
  0x180086500 = `{int ok; CRITICAL_SECTION cs}`.
- Initialized via 0xf740 (`InitializeCriticalSectionAndSpinCount(&+8, 0xFFF)`).
- `mode = 1` inserts (JView constructor view 0xfb5b), `−1` removes (destructor 0x14bc3), `0` looks up
  (0x1982c and 0x21a6b).
- Before every access:
  ```
  0xb83e  call 0x16740          ; EnterCriticalSection(&lock.cs) (0x1675c), guard = &lock
  0xb84c  cmpl $0,0x10(%rax)    ; lock+0x10 = cs+8 = CRITICAL_SECTION.LockCount
  0xb850  je   0xb991           ; == 0 → return "not found" (NULL) without inserting/searching
  ```
  The same pattern is at 0xb4fe/0xb50c/0xb510 in 0xb4a0.
- **Windows (Vista+):** A held, uncontended lock has `LockCount = −2` (≠ 0), so the check never triggers.
- **Wine** retains NT4 semantics: `RtlEnterCriticalSection` performs `InterlockedIncrement(&LockCount)` from −1, so a held
  lock has `LockCount = 0`. Thus **every** call to 0xb7e0 returns NULL:
  - the JView constructor **never** inserts;
  - JView vfunc+0x80 (0x19740) always aborts immediately at 0x19834;
  - no `GetSupportedFeatures`, no controller, no Attach, hence neither cube nor rectangle overlay.

  In addition, raw/touch input, HUD event forwarding, and more are dropped in 0x19740, and 0x21a6b searches in vain
  as well.
- A scan of all SE modules for the same code pattern (`call; mov rax,[rsp+x]; cmp dword [rax+0x10],0; je`) finds it
  only in view.dvx at these two sites. Hits in `ProESEServerSide.dll` and `VoxelSolver_Main.exe` are likely unrelated.

**Targeted change (fixes the root cause, not the symptom).** `MEMDC_GL_HUD_VIEW=fix`, DLL `4f12d982…88fd`:
1. As soon as view.dvx is loaded (at the next `wglMakeCurrent`), both conditional jumps `je` at view.dvx+0xb510 and
   +0xb850 are replaced by a 6-byte NOP. The bytes are verified beforehand (`83 78 10 00 0f 84 3b 01 00 00`). This
   produces exact Windows behavior: execution always continues after `EnterCriticalSection`.
2. Because the JView constructor may have already run earlier and its insertion may have gone nowhere, the hook before
   vfunc+0x80 checks with the same call as the original, `0xb7e0(this,0)`. If that is NULL, it inserts once, just as the
   constructor would have done: `0xb7e0(this,1)`.
   The constructor also fills the second table: `0xb4a0(this+0x30,1)` (view 0xfb69). Until 2026-12-24 the hook did not
   repair that one, see "The cube in a sketch" below.
3. The +0x48c fallback from 7.6 remains as a safeguard. It no longer triggers once the original itself reaches 0x198f8.

The log shows `b7e0=…` per JView. Every mode looks up first, even without `fix`; without `fix`, a NULL result confirms
the root cause.

Quit Solid Edge:

```bash
cd ~/solidedge && source env.sh && "$WINESERVER" -k
```

Start:

```bash
cd ~/solidedge && MEMDC_GL_HUD_VIEW=fix MEMDC_GL_FRONT_FLUSH=1 MESA_WRAPPER=1 MEMDC_GL_DEBUG=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par' ./mesa-test.sh zink 150
```

Analysis:

```bash
grep -a -E "fix|JView|HUD-Bedingung|HUDCamera|Aktivität" ~/solidedge/logs/mesa-zink-mesa-22.0.3-p.log | head -60
```

Expected:
1. `fix: view.dvx+0xb510 … entfernt`, likewise `+0xb850`;
2. `fix: JView … nachgetragen (… suchen → <JView>)`;
3. JView line with `b7e0=<JView>`, then `+4d0≠0`, `+490≠0`, `+4d8=1`;
4. `JGetBufferRegionLevel(0x1011d23) = 2, Aufrufer view.dvx+0x19b6a → HUD-Bedingung`;
5. `glBegin aus HUDCamera` > 0, cube in the window screenshot;
6. `Aktivität` lines during rectangle dragging.

If item 2 fails (`suchen → 0`), the patch did not take effect: check bytes or timing.

**The cube in a sketch (2026-12-24).** Outside a sketch the cube worked, in a sketch it ignored the mouse.
- `0xb4a0` is a second table with its own lock. It holds the `IJView` interface of every view (`JView+0x30`).
- Its only lookup is at view 0x19d72, for views of type 4 (nested in another view). Such a view does not handle the cube
  itself. It asks its core for the parent view (`IJView` vtable+0x60), looks that up in `0xb4a0` and calls the parent's
  vfunc+0x80 with the parent's window. If the parent is not in the table, the message counts as "not for the cube".
- A part's view is built before the first `wglMakeCurrent` after view.dvx loads, so before the NOP patch, and its entry in
  `0xb4a0` is lost. The hook repaired `0xb7e0` only. It now does the same for `0xb4a0`.
- Confirmed on 2026-12-24 with `MEMDC_GL_TRACE_UI=1`: the part's view "was missing from the table of parent views, added",
  then the sketch's view logged `type 4 (nested), input goes to` that same view, `which is registered`. The cube works in
  the sketch. For views that are not nested the line says "NOT registered"; that is normal, they never use this table.

### 7.8 Alignment with Track (b) (`docs/hud-b-refresh.md`)

- Track (b) shows: JView::WindowProc (view 0x242c3) routes every message to the 3D window through vfunc+0x80 (0x19740).
  HUD_REFRESH only goes to `HUDController::OnMessage` (Visual 0x1f8120) when JView+0x4d0 ≠ 0, and from there to
  redrawing (`JCanvas::SendOpcode(12)` → render 0x1b310). Because 0x19740 aborts at 0x19834 (7.7), +0x4d0 is never set.
  **Thus the rectangle fails for the exact same reason as the cube.** The `MEMDC_GL_HUD_VIEW=fix` change should bring
  both back.
- Correction to Section 2: In the active assembly environment, the select command is `JAsmSmartLocateCmd` in
  **ACASM.DCX**, not `JMSmartLocateCmd` in partDcx. The mechanism is the same: ACASM.DCX also contains the IIDs
  IJRenderLite `{600DF00D-…}` and IHUDTransient `{…-8005}` (scan in 3). The partDcx addresses in 2.1 apply to the part
  environment.

## Tools

The helper scripts live only in the session scratchpad (`…/scratchpad/re/`):
- `pe.py`: sections, exports, imports, `.pdata`, RTTI, and vtables;
- `dis.py`: disassemble a function via `.pdata`, annotated with imports, exports, strings, GUIDs, vtables, and Visual's
  GL table (`gltab.pkl`);
- `vt.py`: dump vtable;
- `seclasses2.pkl`: CLSID → (name, module) from `SEClasses.dll`.
