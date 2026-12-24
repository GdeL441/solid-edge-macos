# Why the Interface Reacts Late, and What Changed

As of 2026-12-24, MetalSharp Wine 17.0. Read from the code of `jengine.dll` and one 30 s profile from the Mac (23 December).
**The effect inside Solid Edge has not been measured yet**: the times below come from a test program on Linux with Wine 9.0.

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

## Not solved by this

- Creating the windows of a command bar, up to half a second for some commands.
- Enhanced tooltips: loading one blocks the interface for up to 0.7 s. `SE_ENHANCED_TOOLTIPS=0` gives plain ones.
