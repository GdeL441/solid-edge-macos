# Why the Interface Reacts Late, and What Changed

As of 2026-12-24, MetalSharp Wine 17.0. Read from the code of `jengine.dll` and one 30 s profile from the Mac (23 December).
The times below come from a test program on Linux with Wine 9.0. In Solid Edge on the Mac (24 December, `perf5` lines) the
refresh now takes about 1 to 4 % of the time while working, but **the hover highlight felt just as late as before**: the
refresh was a real cost, not the reason for that delay. That reason is in "Hover highlight and command bar" below.

## Cause

Everything on screen is handled by one thread. After each message that is not a mouse move, `jengine.dll` counts up from 0
while no new message arrives. Each step asks `PeekMessageW` if there is one. At step 1000 it refreshes the state of all
toolbar buttons (`JApplication::UpdateToolBarButtons`), at step 10000 it stops. A refresh cannot be interrupted, so a hover
highlight or a click that arrives in the meantime has to wait for it. In the profile:

- 28.6 % of the working time went into this refresh. It visits every child window of the frame, and MFC finds each one by asking
  for the first child and the next neighbour, which are requests to another process in Wine. Then it visits every top-level
  window of the desktop.
- About 10 % went into `PeekMessageW`.
- Gecko, which draws the tooltips, posted over 1000 messages to a window of its own. Each of them started the counting,
  and with it the next refresh, all over again.

## Changes (`opengl-wrapper/ui_idle.h`)

| Change | Test program | Switch off with |
|---|---|---|
| Get all windows for a refresh as one list | 276 of 420 windows updated: 21.7 ms before, 10.2 ms after | `MEMDC_GL_IDLE_WALK=0` |
| While the queue is empty, look at it at most every 0.2 ms | 1000 steps: 26.4 ms before, 0.1 ms after | `MEMDC_GL_IDLE_PEEK=0` |
| Internal messages of Gecko and WebView2 start no refresh; one follows after 250 ms without messages | 4 messages: 5 refreshes before, 1 after | `MEMDC_GL_IDLE_QUIET=0` |
| Until the first tooltip, every message made the wrapper search the disk for `mshtml.dll` | not measured separately | |

No Solid Edge file is changed; the wrapper redirects imports of `jengine.dll` in memory.
`./opengl-wrapper/tests/run-ui-idle-test.sh` compares the replacements with the plain calls. With `MEMDC_GL_PERF=1`,
`logs/start.log` gets a `perf5` line with the number of refreshes and the time they took.

## Hover highlight and command bar (`opengl-wrapper/ui_tools.h`)

Found in a timeline from the Mac (24 December) and the code of the modules named here. Tried in Solid Edge on the Mac: the
highlight of the Select tool is much better, and tools start faster. The other commands were added after that.

| Cause | Change | Switch off with |
|---|---|---|
| Every command that highlights what is under the pointer restarts a timer at each mouse move and only looks for the object when it fires: 15 ms in the Select tool (`acasm.dcx`) and for reference planes (`partDcx.dll`), 30 ms in sketch and draft commands (`i2d.dcx`, `dtldcx.dcx`), 40 ms in the measure tool (`pshrDcx.dll`). A Mac reports moves about every 8 ms, so it fired after the mouse had stopped. | In all modules with commands (`*dcx*`, and `AsmDvx.dll` and `CMDSPT2D.dll` for assemblies and drawings), a timer of up to 60 ms that is already running goes on while the mouse moves, and the first wait is 15 ms for all. Longer ones still wait for the mouse to rest (QuickPick: 700 ms). Test program, 1 s of moves: fired 0 times before, 41 times after. | `MEMDC_GL_HOVER_TIMER=0` |
| Before showing the command bar, `jengine.dll` asks `control.dll` if its window is on the screen. That takes monitor minus work area for the taskbar. With a menu bar and a Dock this is not one rectangle, `SubtractRect` returns the whole monitor, and the answer is always no. `jengine.dll` then closed the window and built a new one, once for each group of buttons: 8 times, about 0.4 s of the 1 s it took to start Smart Dimension. | A window whose middle lies in the work area of a monitor is on the screen. | `MEMDC_GL_ONSCREEN_FIX=0` |
| A click in Smart Dimension lays out the command bar, about 90 ms each time and up to twice per click, before the box for the size opens. | The layout follows once the box is painted: when nothing else is waiting, before the next key, click or command, and 120 ms after the click at the latest (`opengl-wrapper/ui_bar.h`). **Not tried in Solid Edge yet.** | `MEMDC_GL_BAR_LATER=0` |

## Boxes over the 3D view (`opengl-wrapper/ui_hole.h`)

WineMetalGL puts the 3D view in a Metal layer above the rest of the window and cuts a hole into it for each child window. A
hole with a new position or size waits 250 ms (`HOLE_DELAY_MS` in its `unix_window.m`), so that a child with a layer of its own
never shows white. The box to type a size (`SEActionHandlePanel`) is such a child window: it was open, but not visible, for a
quarter of a second, and again each time it moved or changed its size. The wrapper shortens the wait to 15 ms. It changes one
pointer in the memory of `winemetalgl.so`, no file; a version that looks different is left alone. With the timeline on, the log
says `boxes over the 3D view show after 15 ms instead of 250` when it worked. `MEMDC_GL_HOLE_DELAY=250` switches it off.
Tried in Solid Edge on the Mac: the size box opens much quicker.

## Not solved by this

- Creating the buttons of a command bar and laying it out: about 90 ms per layout, spread over many small steps.
- Enhanced tooltips: loading one blocks the interface for up to 0.7 s. `SE_ENHANCED_TOOLTIPS=0` gives plain ones.

## Timeline: `MEMDC_GL_TRACE_UI=1`

Off by default. Writes `ui` lines to `logs/start.log` for the UI thread: each message that took 5 ms or more or showed a
picture, how long it had waited in the queue, windows created or shown meanwhile, and idle work between messages. `@7` is a
call stack, printed in full once. A `calls` line sums up the window and text calls of a message of 30 ms or more. Nothing is suspended or sampled. Key presses appear without the key.
`box` lines give each time a child window of the 3D view shows, hides, moves or changes its size.
`handled` is the whole way of a key through the main loop, `all painted` the time until nothing was left to do after it.
`drawing` lines name the longest stretches between two OpenGL calls before a present.
