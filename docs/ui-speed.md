# Why Everything Outside the 3D View Feels Slow

As of 2026-12-23. MetalSharp Wine 17.0 (Wine 12.0-rc1). The cause was found in a `start.log` with `MEMDC_GL_HANGLOG`
from the Mac. The times below were measured on Linux with an unpatched Wine 12.0-rc1. **None of this has been timed on
a Mac yet**, that is what the profile in section 4 is for.

## 1. Summary

In Wine, windows, messages and the registry live in a second process, `wineserver`. A call that takes well under a
microsecond on Windows becomes a round trip between two processes, here about 25 µs. Solid Edge makes thousands of them
per command. OpenGL no longer plays a part in the stalls that are left in the log.

| Cause | Before | After | Switch |
|---|---|---|---|
| A sketch is open: each sent window message | 108 µs | 0.3 µs | `MEMDC_GL_OLEMENU_HOOKS=1` for the old way |
| A sketch is open: create and destroy a child window | 3.2 ms | 1.5 ms | same |
| Mouse message: look up a preference that was never stored (set of 41) | 2.3 ms | 0.04 ms | `MEMDC_GL_REG_CACHE=0` |
| Until the first tooltip: every message made the wrapper search the disk for `mshtml.dll` | 0.26 ms | 0.08 ms | |
| Main window gets the title it already has: new layout of the whole frame | not measured | skipped | |

A stand-in for a command bar (20 windows with 40 messages each) took 150 ms in a sketch before and 26 ms after.

## 2. Causes

**Sketch hooks.** A sketch is an in-place active OLE object. For as long as it is open, ole32's `OleSetMenuDescriptor`
keeps a `WH_CALLWNDPROC` and a `WH_GETMESSAGE` hook on the UI thread, to pass menu messages of the frame on to the
object. Without such a hook Wine calls a window procedure of the same thread directly. With one, each `SendMessage` is
four requests: `start_hook_chain`, `get_window_property` (ole32 looks for its property), `get_hook_info`,
`finish_hook_chain`. Requests per operation, counted in the `wineserver` log:

| Operation | Without hooks | In a sketch |
|---|---|---|
| `SendMessage` | 0 | 4 |
| `SetWindowPos` | 7 | 21 |
| Show or hide | 11 | 30 |
| Create and destroy a child window | 50 | 114 |

**Preferences.** jengine has a mouse hook that asks for the preference `CommandBarMinimized` on every mouse message. Its
preference reader looks in memory first. If the value was never stored, it reads the complete registry key of that set
again, two requests per value, every time. One of the four remaining stalls in the log was caught right there.

**Title.** ToolkitPro answers each `WM_SETTEXT` of the main window with `RecalcFrameLayout`, even for the same text. One
stall of 0.8 s in the log was caught in there. The log does not say if the text was the same; `same_title` in the `perf5`
lines counts how often it is.

## 3. Fixes

All in `opengl-wrapper`, no Solid Edge file is changed.

- `ui_speed.h`, `ui_ole_*`: ole32's calls to `SetWindowsHookExW`, `UnhookWindowsHookEx` and `CallNextHookEx` are
  redirected. While jengine is inside `OleSetMenuDescriptor`, ole32 gets handles that are not real. The wrapper watches
  the frame window and calls ole32's own two hook procedures for the four sent messages and the one posted message they
  look at. Anything unexpected (another thread, a second frame) falls back to real hooks.
- `ui_speed.h`, `ui_reg_*`: a key that jengine opens read-only three times within ten seconds is read once and then
  answered from memory. `RegNotifyChangeKeyValue` drops that copy as soon as anyone changes the key.
- `memdc_gl.c`: a flag from the DLL load notification replaces the search for `mshtml.dll`; the same title is skipped.
- `MEMDC_GL_UI_PRIORITY=2` raises the UI thread's priority, because threads in Wine run below the interface threads of
  native Mac apps. **This one is a guess**, it cannot be tried on Linux.

`./opengl-wrapper/tests/run-ui-speed-test.sh` compares all of it with the plain Windows calls: 252 checks.

Looked at and left alone: the wrapper's own window event hook. WineMetalGL needs window events too, so they would cost
nearly the same without it, and its work added up to 0.1 s in a session of 65 s.

## 4. What is left: the profile

```
./start.sh --profile
```

Work for a few minutes on whatever feels slow, preferably one thing at a time, then close Solid Edge. `logs/start.log`
gets a block every half minute:

- `machine`: the real clock speed of the UI thread's core and the price of one round trip. A performance core of an M4
  Pro does more than 4 GHz. A value under 3 means that macOS runs Solid Edge on the slow cores.
- `message`: time per kind of window message.
- `api`: Solid Edge function and the system function it was waiting for.
- `self`, `total`: time per function, without and with everything it called.

Profiling stops the UI thread for a moment every few milliseconds, so leave it off for normal work.
