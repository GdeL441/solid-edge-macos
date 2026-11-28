# "Close Sketch" Does Nothing – Cause and Fix

As of 2026-11-02. Solid Edge 2026 (226.00.01.04), Wine Staging 11.18, Mesa 22.0.3 (zink) with opengl32 wrapper.

## 1. Summary

- **Cause is Wine's `ole32!OleSetMenuDescriptor`.** In Solid Edge, the sketch/profile environment is an in-place active
  OLE object. On exit, jengine calls `IOleInPlaceFrame::SetMenu(NULL, NULL, NULL)` **twice** in a row. Both calls end
  up in `OleSetMenuDescriptor(NULL, hwndFrame, NULL, NULL, NULL)`. The first removes Wine's menu hook and returns
  `S_OK`. The second finds no hook left, and Wine then returns `E_FAIL`. Windows does not report an error in this case,
  otherwise "Close Sketch" would fail there too.
- The `E_FAIL` propagates upward: `IOleInPlaceSite::OnUIDeactivate` (OLESITE.dll) → `JInPlaceObject::UIDeactivate`
  (jengine) → `HProfiles::IHProfilesImp::_EndSketch` (PROFDAX) → `CProfValidateDlg::ExitProfile` (profdcx). There,
  exiting silently aborts. By that point the command bar has already been torn down, which is why the prompt line is
  empty, while the environment remains `LayoutInPart`.
- **It is not a ribbon issue.** The same failure occurs with `Application.StartCommand(10231)` via COM, with the
  green checkmark in the 3D view, and with an empty sketch.
- **Fix:** In the opengl32 wrapper, jengine's import entry for `OleSetMenuDescriptor` is redirected to a wrapper
  function. On removal (`hOleMenu == NULL`), it turns `E_FAIL` into `S_OK`. Switch `MEMDC_GL_OLEMENU=fix`, enabled by
  default in `env.sh`.
- **Confirmed:** With the fix, clicking "Close Sketch" returns to "Ordered Part" (`Part` environment). Afterward the
  sketch command bar shows "Finish", and Sketch 2 / Sketch 3 appear in PathFinder. Two consecutive passes in the same
  session were tested.

## 2. Reproduction

1. `MESA_WRAPPER=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='C:\skizze-test.par' ./mesa-test.sh zink 55`
2. Ribbon "Sketch" (413,95), mouse onto the face (480,650), click there: sketch mode, Line command.
3. Line: click (500,820), click (800,840), Esc.
4. "Close Sketch" (1412,95).

Without the fix, the button highlights, the drawn line disappears from the view, the prompt line remains empty, and the
green checkmark in the view disappears. `ActiveEnvironment` stays `LayoutInPart`. There is neither CPU load nor Wine
errors nor exceptions: with `+seh`, 0 new lines appear in the log on click.

## 3. Isolation: Ribbon or Command?

| Path | Result without fix |
|---|---|
| Ribbon "Close Sketch" (XTPToolBar) | stays in `LayoutInPart` |
| `befehl {"id":10231}` (`Application.StartCommand`, `PartEnvironmentsExit`) | stays in `LayoutInPart` |
| green checkmark at top left of 3D view | stays in `LayoutInPart` |
| closing an empty sketch (no line) | stays in `LayoutInPart` |
| context menu (right-click in view) | No menu appeared at all in these tests, see 8 |

Other commands run normally in sketch mode, e.g., `befehl 25011` (Circle): command bar and prompt appear. A second
close attempt in the same session does nothing anymore. It does not reach `_EndSketch` because UI deactivation has
already half-run. Therefore each measurement run requires a restart.

Command IDs: The ribbon sends `WM_COMMAND 0x27f7` (10231) to the main window (`EngineFrame`) inside XTPToolBar's
`WM_LBUTTONDOWN` tracking. According to `control.dll` (RVA 0x2e4ab9/0x2e579b), 0x29b5 and 0x2caf also map to 10231.
`SECmdMap.xml` only knows 10231 as "Close 3D Sketch". There is no dedicated constant for "Close Sketch" in
`constant.tlb`. `PartEnvironmentsExit` = 10231 is the matching command.

## 4. What Was Ruled Out

- **Hidden or modal dialog:** There is none. All top-level windows were enumerated (custom `enumwin.exe` in the same
  wineserver). The main window is enabled and there is no visible or disabling popup. The only hidden `#32770`
  (210×210 at −105,−105) already exists before the click.
- **Swallowed exceptions:** With `WINEDEBUG=+seh`, not a single exception occurs during the click.
- **Relay trace** (`user32` PostMessage/SetTimer/ShowWindow/SetWindowPos/CreateWindowEx/dialog APIs/MessageBox,
  `ole32.CoCreateInstance`):
  - no MessageBox, no dialog, no CoCreateInstance;
  - the command tears down the Line command bar (`DestroyWindow`), loads `ResDLLs\0007\PROFCMD.drx`, sets the menu
    (`WM_MDISETMENU`) and MDI title, and then returns.
  - The 16 threadpool threads (`ntdll+0x662b0`) created afterward are normal Wine threadpool workers: they are created
    and exit throughout the entire session, 161 in total. They are unrelated to the bug.

## 5. Command Path (Measured)

Measured with a small in-process tracer (`tools/setrace.c`, see 7). It sets int3 breakpoints and prints call stacks.
The key was a breakpoint on `JUtil.dll!HRerrEx`: that is Solid Edge's error logging function, receiving HRESULT, source
file, line, and function name.

```
HRerrEx 80004005  z:\ENGINE\SRC\APP\DEV\Jipobj.cpp  Line 879   JInPlaceObject::UIDeactivate
HRerrEx 80004005  P:\PROFILE\SRC\DAX\DEV\HPROFILS.CPP          HProfiles::IHProfilesImp::_EndSketch
HRerrEx 80004005  P:\PROFILE\SRC\DCX\DEV\PFVALDLG.CPP  Line 3006 CProfValidateDlg::ExitProfile
```

Call stack (module+RVA, innermost frame at top):

```
ole32!OleSetMenuDescriptor(NULL, hwndFrame=0x1009A, NULL, NULL, NULL)  → E_FAIL
jengine+0x1477c0   IOleInPlaceFrame::SetMenu (return = result of OleSetMenuDescriptor, tail at +0x147938)
OLESITE+0x2dc90    IOleInPlaceSite::OnUIDeactivate (calls SetMenu at +0x2dd16, result to ebx at +0x2dd1e,
                   returned directly due to flag 0x10000 in [site+0x98])
jengine+0x385220   JInPlaceObject::UIDeactivate (calls site->OnUIDeactivate(FALSE) at +0x385281, HRerrEx line 0x36f)
jengine+0x3839ba
PROFDAX+0x3bf89    HProfiles::IHProfilesImp::_EndSketch
profdcx+0x2bfe2 / +0x2bec2 / +0x3910e   CProfValidateDlg::ExitProfile …
profdcx+0x1a20c    command execution (function +0x1a100)
cmdspt+0x28ced → jengine+0x50d71 … ACASM.DCX+0x18dedc … jengine WM_COMMAND handling (+0x2723f1)
```

Both `SetMenu(NULL)` calls on exit, measured with the test wrapper:

```
OleSetMenuDescriptor(0xBA00D8, 0x1009C, 0x500F4) = 0             ← on entering sketch (hook installed)
OleSetMenuDescriptor(NULL,     0x1009C, NULL)    = 0             ← jengine+0x383ca4 (JInPlaceObject, part of UIDeactivate)
OleSetMenuDescriptor(NULL,     0x1009C, NULL)    = 0x80004005    ← via OLESITE OnUIDeactivate → SetMenu
```

## 6. Cause in Wine

`dlls/ole32/ole2.c`, `OleSetMenuDescriptor`: in the `hOleMenu == NULL` branch it has
`if (!OLEMenu_UnInstallHooks(tid)) return E_FAIL;`. `OLEMenu_UnInstallHooks` returns FALSE when no hook entry exists
for the thread. Thus a second removal is an error under Wine. Under Windows it is not: Solid Edge calls this exact
sequence and treats the result of the second call as fatal, yet "Close Sketch" works on Windows.

**Proposal for Wine upstream:** In the removal branch, return `S_OK` when no hook is installed and only run
`RemovePropW`.

## 7. Fix (Implemented)

### 7.1 Changes

- **`opengl-wrapper/memdc_gl.c`**
  - New functions `osmd_stub` and `olemenu_fix_einrichten`, placed right before `wglMakeCurrent`.
  - Call `olemenu_fix_einrichten()` at the beginning of `wglMakeCurrent`, alongside `hud_hooks_einrichten()` and
    `jview_hook_einrichten()`.
  - Flow:
    - only when `MEMDC_GL_OLEMENU` is set and not `0`;
    - waits until `jengine.dll` is loaded, then runs once;
    - searches jengine's import table for `ole32.dll!OleSetMenuDescriptor` (by name, not fixed address) and replaces
      the IAT entry with `osmd_stub`.
  - `osmd_stub` calls the original and returns `S_OK` instead when `hOleMenu == NULL && hr == E_FAIL`.
  - With `MEMDC_GL_DEBUG=1`, the log shows:
    - `memdc_gl: OleSetMenuDescriptor-Import von jengine.dll umgebogen (fix)`
    - `memdc_gl: OleSetMenuDescriptor(NULL, …): E_FAIL → S_OK (kein Menü-Hook mehr)`
  - Rebuilt with `opengl-wrapper/build.sh`. Only the known warnings occur; `out/opengl32.dll` is updated.
- **`env.sh`:** `export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"` (with comment) after `MEMDC_GL_HUD_VIEW`.
- **`README.md`:** new row `MEMDC_GL_OLEMENU=fix` in the wrapper switch table.
- **`tools/setrace.c`:** new, the in-process tracer, see 7.3.

Why via the wrapper: It is the only custom code already running inside Edge.exe. The view.dvx fixes already live there.
jengine is the **only** Solid Edge module that imports `OleSetMenuDescriptor` (checked across all
`.dll/.dcx/.dex/.dax/.dvx/.exe` in `Program`). The IAT hook does not depend on Wine byte sequences and modifies no
installation file.

The new `opengl32.dll` is deployed by `mesa-test.sh` with `MESA_WRAPPER=1` and by `install-opengl.sh`. In the prefix,
it is already present next to Edge.exe from the test run.

### 7.2 Considered Alternatives

- **2-byte patch in OLESITE.dll:** RVA 0x2dd1e `89 c3` (`mov ebx,eax`) → `31 db` (`xor ebx,ebx`), i.e., ignore the
  result of SetMenu. This only affects that single site and modifies a Solid Edge file. Rejected.
- **Patched ole32.dll as native override:** Affects all programs in the prefix and is risky for a core DLL. Rejected.

### 7.3 Tool `tools/setrace.c`

int3 breakpoints with Vectored Exception Handler. The DLL is loaded into Edge.exe via `mcp/capture/secapture-inject.exe`
and controlled via `C:\setrace\cmd.txt`.

- **Options:** register conditions, call stack via `RtlVirtualUnwind`, stack arguments and strings, virtual method
  target (`vt=`).
- **Runs under Wine/Rosetta:** the trap flag for re-arming works.
- **Safe:** Unlike relay on KERNEL32/ntdll, Edge.exe does not crash.

Example used to find the root cause:

```
bp JUtil.dll HRerrEx max=10 bt=14 stk=7 str=1
bp OLESITE.dll 0x2dd0b vt=50 label=frame_SetMenu
bp ole32.dll OleSetMenuDescriptor max=20 bt=8
```

## 8. Confirmation and Open Points

- **Screenshots with fix** (without injection, just the new wrapper):
  - after click: title "Solid Edge 2026 - Ordered Part - [skizze-test.par:1]", Part ribbon, "Sketch" command bar with
    "Finish" and name "Sketch 2", the drawn line is visible;
  - after "Finish": Sketch 2 is in PathFinder, the command prompts for the next plane as usual;
  - after Esc: Select tool.
- **Second pass** in the same session: Sketch 3 is created, environment is `Part` again. The log shows the
  `E_FAIL → S_OK` entry twice, once per close.
- **Not tested:**
  - Feature profile environment (e.g., Extrude interactive → draw profile → Close). It goes through the same
    `HProfiles::_EndSketch`/`UIDeactivate` and should therefore be fixed as well.
  - Synchronous Part, Sheet Metal, Assembly.
  - Normal launch via `start.sh` with Mesa 26.2.4. The fix is in the wrapper there as well as soon as `install-opengl.sh`
    copies the new version.
- **Open: Context menu.** A right-click (via SendInput) in the 3D view of the sketch produced no context menu in this
  run (window under cursor: "Jupiter 3D View"). This was not investigated further and is independent of this bug.

## 9. Addendum: Open-Contour Warning – Does the Fix Bypass Profile Validation?

Trigger: According to the user, Solid Edge on Windows shows a warning when closing a sketch with an open contour. With
`MEMDC_GL_OLEMENU=fix`, our open sketch is accepted without a warning.

### 9.1 Summary

- **The fix does not bypass validation.**
  - Profile validation runs in profdcx **before** exiting the environment.
  - `OleSetMenuDescriptor` (and thus the fix) is only called afterward, and only if validation passed.
  - Even **without** the fix, validation reported "valid": the original `E_FAIL` came from `profdcx+0x2bf40`, and that
    function is only reached in the valid branch (`HRerrEx` line 0xbbe, Section 5).
- **The warning mechanism works under Wine with the fix.** For an invalid feature profile (self-intersecting chain in an
  extrusion), the **Profile Error Assistant** appears visibly in the window screenshot. It shows the message "The
  profile is self-intersecting. The highlighted elements overlap …" as well as the "Failed Feature" and "Sketch"
  buttons. Solid Edge properly remains in the profile environment.
- **For a normal sketch ("Sketch" command), profile validation returns zero errors**, regardless of what the contour
  looks like:
  - open,
  - self-intersecting,
  - closed rectangle (shaded as a closed region).

  All three take the same path in profdcx: "no errors → valid → exit environment". Neither a dialog nor a MessageBox is
  created. Only the normal command bars of partDcx/i2d (`CreateDialogIndirectParamW` from cmdspt) are newly created.
- I found no mechanism in profdcx/PROFCMD that warns on an open contour of a normal sketch. Under Wine it is neither
  triggered nor suppressed. Whether Windows really warns here cannot be established without a Windows comparison. Most
  likely, the user saw the Profile Error Assistant / profile validation for **feature profiles**. That works, see above.
- **Therefore, no change to the fix is needed.** To investigate further, we need text or a screenshot of the Windows
  warning. With the text, the resource and thus the generating code can be found directly.

### 9.2 Where the Warning Would Be Generated (profdcx, Static and Measured)

- **Exit:** `profdcx+0x1a100` is the command execution on exit.
  - If `[cmd+0x468] == 0` (measured for Sketch and Extrude), it goes to `0x38f50` and then to
    `CProfValidateDlg::ExitProfile` (`0x2bea0`).
  - Otherwise it goes to `0x39210`. There a `CProfValidateDlg` (0xfa0 bytes) is created and on errors displayed via
    `CDialog::Create(0x41c)`.
- **`ExitProfile` (`0x2bea0`):** First `0x31d20` = validation.
  - valid → `0x2bf40` (`_EndSketch` → `UIDeactivate` → `SetMenu` → `OleSetMenuDescriptor`);
  - invalid → `0x2be70`/`0x331a0`/`0x333a0` (show errors, environment remains).
- **`0x31d20`:** valid = `!(error_count > 0) || 0x31440()`. The error count is in `[dlg+0x960]` (count of an MFC list
  starting at `+0x950`), queried at `0x33e00`. The list is populated by live validation during drawing according to the
  calling command's criteria.
- **Dialogs** in `ResDLLs\0007\PROFCMD.drx`:
  - 1052 (0x41c) "Profile Error Assistant" with Review, Fit View, Delete, Convert to Construction, and Failed Feature;
  - 1053 "Profile Validation";
  - message strings including 9 "The profile is not closed. The highlighted elements are not connected.", 18
    "self-intersecting", 109 "Multiple open profiles …".
- It is a **custom MFC dialog** (`CreateDialogIndirectParamW` from mfc140u, called by `profdcx+0x39101`). It is neither
  WebView2- nor D2D-based, nor a MessageBox.

### 9.3 Measurements (Tracer `tools/setrace.c`, Breakpoints in profdcx and user32)

| Case | Error count `[dlg+0x960]` | ExitProfile | Dialog/MessageBox | Result |
|---|---|---|---|---|
| normal sketch, open chain of 3 lines | 0 (`0x31d4a`) | valid (`0x2bebd`) | none | `Part` environment, "Finish" command bar |
| normal sketch, self-intersecting chain | 0 | valid | none | `Part` |
| normal sketch, closed rectangle (shaded) | 0 | valid | none | `Part`, Sketch 5 created |
| extrusion, open chain (single open profile is allowed) | 0 | valid | none | proceeds to "Side" step |
| extrusion, self-intersecting chain | > 0 (`0x31d39`, `0x31440` = 0) | **invalid** (`0x2becf`) | `CreateDialogIndirectParamW` from `profdcx+0x39101`, Profile Error Assistant **visible** | stays in profile, no `OleSetMenuDescriptor` |

Typical Wine causes are thus ruled out:
- A dialog that is created but not visible: For a normal sketch, none is created. The Profile Error Assistant appears
  when needed, visible and in the right place (above PathFinder).
- A silently failed creation: There is no `HRerrEx` and no dialog call.
- A changed order: Validation is before `_EndSketch` in the code, independent of the fix.

With `enumwin.exe`, after closing only the known hidden windows are visible, including `BalloonHelpClassDS`, tooltips,
and `#32770`, but no new popups.

## 10. Addendum 2: "The Profile Is Not Closed" (Profile Error Assistant as on Windows)

Trigger: According to the user's screenshot, Windows shows the Profile Error Assistant with message 9 "The profile is not
closed. The highlighted elements are not connected.", plus "Save as: [Failed Feature] (grayed) [Sketch] [Help]".

From this section onward, all inputs ran via `methode: post` or COM (`StartCommand`, `Documents.Add`). The user's mouse
cursor was no longer moved.

### 10.1 Summary

- **Under Wine, the exact same message appears whenever the "closed" rule applies.**
  - Test case: new part (Part2, no body yet), Extrude, Coincident Plane "Top (xy)", a single open line in empty space,
    "Close Sketch".
  - Result: Profile Error Assistant with "The profile is not closed. The highlighted elements are not con…", "Failed
    Feature" grayed out, plus "Sketch" and "Help". This matches the Windows screenshot.
  - Clicking "Sketch" creates Sketch 1 and returns to the Extrude command, as expected.
- **The validation itself computes correctly under Wine.** `Profile.End(igProfileClosed)` via COM in a new part returns
  −103 for an open profile and 0 for a closed rectangle. −103 is the code that profdcx maps to message 9.
  - A floating-point, FPU/MXCSR, or Parasolid discrepancy is thus ruled out.
  - There is no `HRerrEx` from the validation chain. The only `HRerrEx` in this timeframe comes from
    `EXPRDVX!JVarListener::ComputeImp::EnumValues` (0x80040225) and is unrelated to validation.
- **In `skizze-test.par`, Solid Edge does not require closedness at all.** That is due to the command context and not
  Wine:
  - The Extrude command (partDcx) specifies the validation criteria.
  - For the existing part with a body, it specifies `0x22008`, i.e., *no* `igProfileClosed`, but
    `igProfileNoSelfIntersect` (8), `igProfileAllowNested` (0x2000), and bit 17 (0x20000).
  - For a part without a body, it specifies `0x2009`, with `igProfileClosed` (1).
  - Therefore, the "Extrusion, open profile" test from Addendum 1 (in skizze-test.par) reported 0 errors. This also
    applies in empty space without touching edges: a single open profile is allowed there per the criteria.
- **In a standalone sketch** ("Sketch" command), there is no "closed" requirement. Measured criteria were `0x100000`
  with feature type 0x12, without bit 0. A warning on an open contour is therefore not intended there. The Windows
  screenshot with "Failed Feature/Sketch" belongs to a feature profile.
- **The `MEMDC_GL_OLEMENU` fix bypasses nothing.** Validation runs before exiting the environment. If the profile is
  invalid, `OleSetMenuDescriptor` is not even called. No change is needed.

### 10.2 Measured Chain (Tracer `tools/setrace.c`)

| Case | Criteria on entry to profhlp (`r9` at `profhlp+0xe770`) | to profDex `0x9df00` (`rdx`) | `profDex+0x9ef09` (set −103) | Result |
|---|---|---|---|---|
| new part without body, Extrude, open line | `0x2009` | `0x2009` | **yes** | error present, Profile Error Assistant "not closed" |
| skizze-test.par with body, Extrude, open line in empty space ("Top" plane) | `0x22008` | `0x22008` | no | no errors, proceeds to "Side" |
| skizze-test.par, Extrude, self-intersecting (Addendum 1) | – | `0x22008` | – | error "self-intersecting", Assistant visible |
| skizze-test.par, "Sketch" command, open line | `0x100000` (type 0x12) | `0x100000` | no | no errors, `Part` environment |
| COM `Profile.End(1)`, new part | – | `1` | yes | −103; closed rectangle: 0 |

### 10.3 Where the Rule Lives

- **partDcx** chooses criteria according to the command state `[cmd+0x1848]`:
  - at 2 or 4: `0x22008`, open allowed (`partDcx+0xbfb9b`/`0xbfba7`);
  - at 1: `0x2009`, closed (`0xbfbb6`);
  - at 0x10: `0x22038`.
  - Likewise `0xc2ce7`/`0xc2d3d`.
- **profhlp:**
  - Function at `profhlp+0xe770` receives the criteria (r9) and feature type (r8) and calls validation `profDex+0x9df00`
    (return `profhlp+0xeb60`).
  - Exception for legacy documents: if `partSvc!JMGetFeatureComputeVersion` is less than 5 and
    `JMGetActiveMPartOwnerCount` = 1, `0x2009` is relaxed to `0x22008` (`profhlp+0xe860`).
  - In both tests, the compute version was ≥ 5; the relaxation was not taken.
- **profDex `0x9df00`:**
  - Criteria in `edx`. If bit 0 (`igProfileClosed`) is set and the chain is open (`profDex+0x109810` returns "not
    closed"), error −103 is recorded (`0x9ef09`).
  - Bit 17 (0x20000) instead checks "multiple open profiles" (−127).
- **profdcx:**
  - The error list `[dlg+0x950]`/count `+0x960` is populated on close in `0x37770` → `0x35b80` → `0x36212`.
  - Error code → message via the jump table in `0x31d70`: −103 → 9, −104 → 8, −109 → 18.

### 10.4 Incidental Finding

Already right after startup, `Edge.exe` has around 2,000 threads. Over the course of the session it grew to over 3,100,
even without the tracer loaded. At times CPU load reached several hundred percent. Twice, Solid Edge did not respond to
either COM or window capture for over a minute; afterward it resumed on its own or was restarted. This is unrelated to
"Close Sketch" and was not investigated further. However, it would be worth its own look (Wine threadpool, Mesa/zink
threads?).
