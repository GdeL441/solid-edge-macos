# Exit Hang: Window Gone, Edge.exe Remains (as of 2026-11-02)

## Summary

- **Symptom:** After “Exit”, the window disappears, Edge.exe remains stuck with 6–7 threads at 0% CPU, and the
  Dock icon stays forever.
- **Root cause (verified):** Solid Edge cleans up its OpenGL contexts in a **static destructor of `RENDER.DLL`**,
  i.e., only in its `DLL_PROCESS_DETACH` during `ExitProcess`:
  `JRC::~JRC` → `JRC::RemoveAll` → `Visual!uglDeleteContext` → `wglMakeCurrent(NULL, NULL)`.
  By that time, `ExitProcess` has already terminated all other threads (Wine: `RtlExitUserProcess` →
  `NtTerminateProcess(0)`, followed only afterward by `LdrShutdownProcess`). When detaching the context, Mesa 22.0.3
  must flush the command stream of its **Threaded Context** (Zink) and waits in `cnd_wait` (`SleepConditionVariableCS` →
  `RtlWaitOnAddress` → `NtWaitForAlertByThreadId`) for its worker thread. That thread no longer exists, so the
  main thread waits forever while holding the loader lock.
- **The Mac driver is only a consequence:** Choosing “Quit” in the Dock or pressing Cmd+Q afterward sends a Quit Apple Event.
  winemac queries the Windows side (`WM_QUERYENDSESSION`), whose thread is already stuck in `ExitProcess`. Therefore
  the macOS main thread waits in `_handleAEQuit` → `_shouldTerminate`. That is exactly what the user's `sample` showed.
- **Fix:** in the opengl32 wrapper (`opengl-wrapper/memdc_gl.c`, switch `MEMDC_GL_EXIT`, enabled by default).
  Once ntdll reports process shutdown (`RtlDllShutdownInProgress()`), no further calls are forwarded to Mesa. The
  thread's GL dispatch table is set to Mesa's no-op table, and wgl calls report success.
- **Result:** All exit paths terminate in 2–5 s (previously: hangs on all paths that go through `ExitProcess`).

## 1. Reproduction

Development prefix, launched like `start.sh` with `Training\block.par`, exited after 70 s, then `ps`/`sample`:

| Path | How triggered | without fix |
|---|---|---|
| COM `Application.Quit` | `mcp/solidedge_mcp.py --test com_zugriff '{"pfad":"Quit"}'` | **hangs**, 8 threads |
| Close (`WM_CLOSE`) | posted to main window `EngineFrame` | **hangs**, 7 threads |
| Dock Quit afterward | Quit Apple Event (`NSRunningApplication terminate`) | continues hanging, `sample`: `_handleAEQuit` → `_shouldTerminate`, `NtWaitForAlertByThreadId` – same as user |
| Dock Quit directly, unmodified document | Apple Event | exits: winemac itself calls `TerminateProcess` after `WM_ENDSESSION` |

So Dock Quit on a running Solid Edge terminates via `TerminateProcess` without DLL detach. All other paths
(File → Exit, close button, COM) go through `exit()` → `CorExitProcess` → `ExitProcess` and hang. The user's
hang is the consequence: first closing (window gone, process stays), then “Quit” in the Dock (no one left to
respond).

## 2. Evidence: Waiting Thread and Call Stack

`WINEDEBUG=+module` shows the detaches of main thread 0024 during `ExitProcess`. The last line is

```
0024:trace:module:MODULE_InitDLL (00000001042B0000 L"RENDER.DLL",PROCESS_DETACH,0000000000000001) - CALL
```

without `RETURN`. There is no “section … wait timed out” message: Wine's critical sections never block during
process shutdown (`RtlpWaitForCriticalSection` returns immediately when `RtlDllShutdownInProgress()` is true).
So it must be a condition variable, an SRW lock, or `WaitOnAddress`.

Call stack with `tools/stackscan.c` (new, see 6). The tool reads the thread's registers and return addresses on its
stack in the hung process. Shortened; frames are heuristic, and a few stale entries have been removed:

```
rip ntdll.dll NtWaitForAlertByThreadId+0x14
    ntdll.dll RtlWaitOnAddress+0x17b
    ntdll.dll RtlSleepConditionVariableCS+0x36
    kernelbase.dll SleepConditionVariableCS+0x2c
    libgallium_wgl.dll +0x46947b / +0x95823 / … / +0x3192ae      (Mesa: flush, wait on fence)
    libgallium_wgl.dll stw_make_current+0x4fe
    mesaogl32.dll wglMakeCurrent+0xc
    opengl32.dll (wrapper) wglMakeCurrent
    Visual.dll ?uglDeleteContext@@YAHPEAUHGLRC__@@@Z+0x3b         (= wglMakeCurrent(NULL, NULL), Visual 0x38bb75)
    Visual.dll ?RemoveAll@JRC@@QEAAXXZ+0x553
    Visual.dll ??1JRC@@QEAA@XZ+0xea
    RENDER.DLL +0x1bce89 (CRT onexit table, static objects)
    ntdll.dll LdrShutdownProcess+0x9c
    ntdll.dll RtlExitUserProcess+0x28
    kernel32.dll ExitProcess+0xa
    mscoree.dll CorExitProcess+0x10d
    ucrtbase.dll _o_exit+0xaf
    Edge.exe +0x17ac
```

`uglDeleteContext` (Visual 0x38bb40) calls `JRenderCleanup(rc, 0)` and then `wglMakeCurrent(NULL, NULL)`
(import 0x180649c38). The second call unbinds the current context; `stw_make_current` flushes it and waits.

**Cross-check for which Mesa thread is missing:** With `GALLIUM_THREAD=0` (no threaded context, no Zink flush queue)
and **without** the fix, `WM_CLOSE` exits cleanly after 3 s. So Mesa is waiting on its own worker thread. The switch
is not suitable as a permanent solution because it disables Mesa's threaded context for all rendering.

Mesa is aware of this issue: its own `DllMain` deliberately skips cleanup on `DLL_PROCESS_DETACH` when
`lpReserved != NULL` (comment in `libgl_gdi.c`: the order in which threads disappear at process exit is not
reliable). However, Solid Edge's render.dll calls normal GL functions beforehand from its own detach. That works
with a Windows vendor driver, but not with Mesa's threaded context.

## 3. Ruled-Out Candidates

| Candidate | Finding |
|---|---|
| custom d2d1 (shared device, FLS callback) | Its FLS callback runs at the beginning of `LdrShutdownProcess` and returns (frame `d2d1 … RtlProcessFlsData` is deeper on the stack; the thread has already moved on). `DllMain` of d2d1 does nothing on detach. Not involved, no change needed. |
| DXVK 1.10.3 | With the fix, the main thread's detaches run all the way through `ntdll.dll` (341 `PROCESS_DETACH` instead of 202 before the hang), including `D3D11.DLL`, `dxgi.dll`, `d2d1.dll`, `libgallium_wgl.dll`, and `winemac.drv`. No hang. |
| Mesa/Zink queue, `vkDestroyDevice` on unload | Mesa itself does not clean up on process exit (see above). The hang only occurs because Solid Edge calls GL beforehand. |
| Wrapper (helper window, own threads) | The wrapper does not start any threads. It only forwards the call from render.dll (`wglMakeCurrent` in stack). |
| WebView2 child processes | Not in the stack. No leftover processes remain in the prefix after exit. |
| Wine's Mac driver | Consequence only (Section 1) |

## 4. Fix

`opengl-wrapper/memdc_gl.c`, section “Process Exit”:

1. On load, the wrapper resolves `RtlDllShutdownInProgress` (ntdll) as well as `_glapi_set_dispatch` and
   `_glapi_set_context` (Mesa's `libglapi.dll`, or `libgallium_wgl.dll` as fallback on newer builds). It also
   allocates an FLS index with a callback.
2. `wglMakeCurrent` with a non-NULL context registers the thread in the FLS index.
3. **Process exit:** ntdll sets `process_detaching` and then, before any `DllMain` calls, invokes the
   FLS callbacks of the exiting thread (`LdrShutdownProcess` → `RtlProcessFlsData`, Wine 11.21 `loader.c`). The callback
   sees `RtlDllShutdownInProgress() == TRUE` and sets `_glapi_set_dispatch(NULL)` (= Mesa's
   no-op table) and `_glapi_set_context(NULL)` for this thread. These are only thread-local pointers in libglapi,
   not calls into the driver. Afterward, even directly forwarded `gl*` functions do nothing, and `glGetString` returns NULL.
4. In addition, all intercepted entry points that would otherwise reach Mesa (`wglMakeCurrent`,
   `wglDeleteContext`, `wglShareLists`, `wglSwapBuffers`, `wglSwapLayerBuffers`, `glFlush`, `glFinish`) check
   `RtlDllShutdownInProgress()` first. If true, they detach (if not already detached) and report success without
   calling Mesa.
5. Switch `MEMDC_GL_EXIT=0` restores the old behavior (for comparisons only). Without the variable, the fix is active
   so it also works in the installed app whose launcher does not know the variable. `MEMDC_GL_DEBUG=1` logs
   `Prozessende (FLS): GL von Mesa abgekoppelt …`.

**Why this is safe:**

- The fix only triggers once ntdll has already begun process shutdown. By that point Solid Edge has finished its
  own shutdown: documents are saved or discarded (save prompt), the license has been checked out
  (`addinlm.dll` detaches earlier), `exit()` has run Edge.exe's atexit handlers, and .NET has shut down
  (`CorExitProcess`). During normal operation, nothing changes.
- Only GL context cleanup is skipped — i.e., GPU memory, Vulkan objects, and helper windows, which the OS frees
  with the process anyway. This code does not write any files.
- All other DLL detaches continue to run unchanged. A hard `TerminateProcess` would lose them, which is why
  that approach was not chosen.
- Mesa's own behavior is the same: it does not clean up on process exit. The fix simply ensures that Solid Edge's
  own calls do not reach Mesa during this phase either.

## 5. Tests

With fix (development prefix, unless noted otherwise):

| Path | Result |
|---|---|
| COM `Application.Quit` | exits after 5 s, all `PROCESS_DETACH` up to ntdll, no leftover processes |
| `WM_CLOSE` to main window | exits after 4 s |
| Close button / Alt+F4 (`WM_SYSCOMMAND SC_CLOSE`), normal launch without diagnostics | exits after 3 s |
| File → Exit (`StartCommand PartFileExit` = 57665) with modified document, “Save changes?” → “No” | exits after 3 s |
| Dock Quit (Quit Apple Event) | exits after 2 s |
| Cmd+Q | App menu “Quit” item (`terminate:`), same path as Dock Quit. Not triggered separately because real keystrokes would disturb the user working in parallel. |
| **installed app** (`/Applications/Solid Edge 2026.app`, prefix `~/Library/Application Support/SolidEdge2026`, new DLL deployed): `WM_CLOSE` / Dock Quit | exits after 4 s / 2 s |
| without fix (`MEMDC_GL_EXIT=0`), `WM_CLOSE` | hangs (cross-check) |
| without fix, `GALLIUM_THREAD=0`, `WM_CLOSE` | exits (cross-check for Mesa thread) |
| normal launch, window capture | ribbon, 3D viewport (block.par), view cube with labels; selection rectangle visible while dragging |
| `opengl-wrapper/tests/run-memdc-test.sh` | 1 failure (Arial 400 “W” overlap 1007/1234). Identical to the old wrapper (HEAD), so not caused by this change. The process-exit message also appears here. |

## 6. Tool `tools/stackscan.c`

`stackscan.exe <pid> [tid …]` (Windows PID/TID, hex for TID) briefly suspends the thread, reads `CONTEXT` and the
stack bounds from the TEB, and prints all stack values pointing to a return address in a loaded module
(preceded by a `call`). They appear as Module+RVA along with the nearest export. Unlike `winedbg`, it does not
need a debugger thread in the target process and therefore works even while the loader lock is held.

```bash
x86_64-w64-mingw32-gcc -O2 -o stackscan.exe tools/stackscan.c -lpsapi
"$WINE" stackscan.exe 32          # Edge.exe usually has PID 32 (0x20) under Wine; main thread TID 0024
```

The frames are heuristic; older return addresses remain on the stack. A chain is plausible when
each caller at that address calls the next function (e.g., verified via disassembly).

**Caution with the installed app's prefix:** Never launch Wine programs there from a working directory under
`~/Documents`, `~/Desktop`, or `~/Downloads`. The app's wineserver will open that folder, macOS will prompt
(TCC dialog “Solid Edge 2026 would like to access files in your Documents folder”), and the entire wineserver
blocks until answered.

## 7. Distribution

- `opengl-wrapper/build.sh` builds the DLL; `mesa-test.sh` (`MESA_WRAPPER=1`) and `install-opengl.sh` copy
  `opengl-wrapper/out/opengl32.dll` next to Edge.exe.
- The new DLL is deployed in both the development prefix and the installed app's prefix
  (`~/Library/Application Support/SolidEdge2026/prefix/…/Program/opengl32.dll`, with the old file kept alongside
  as `opengl32.dll.vor-beenden-fix`).
- **Still pending:** Without `--selbst-bauen`, `setup.sh` downloads `opengl32.dll` from GitHub Release v1.0. That
  version does not have the fix; the release and `SHA256SUMS` must be re-uploaded. The template in the app bundle
  (`/Applications/Solid Edge 2026.app/Contents/Resources/prefix`) and the DMG also still contain the old DLL:
  rebuild with `./setup.sh --app` or `build-dmg.sh`.
