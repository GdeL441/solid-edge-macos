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
| A click in Smart Dimension lays out the command bar, about 90 ms each time and up to twice per click, before the box for the size opens. | The layout follows once the box is painted: when nothing else is waiting, before the next key, click or command, and 120 ms after the click at the latest (`opengl-wrapper/ui_bar.h`). The size box sets the focus to its own field while that is still hidden; this used to bring the layout forward, 52 to 56 ms before the box in each of the five clicks of a run. Now only a hidden field of the command bar does. In Solid Edge the click takes about 105 ms instead of 175, and the box appears at once. | `MEMDC_GL_BAR_LATER=0` |

## Boxes over the 3D view (`opengl-wrapper/ui_hole.h`)

WineMetalGL puts the 3D view in a Metal layer above the rest of the window and cuts a hole into it for each child window. A
hole with a new position or size waits 250 ms (`HOLE_DELAY_MS` in its `unix_window.m`), so that a child with a layer of its own
never shows white. The box to type a size (`SEActionHandlePanel`) is such a child window: it was open, but not visible, for a
quarter of a second, and again each time it moved or changed its size. The wrapper shortens the wait to 15 ms. It changes one
pointer in the memory of `winemetalgl.so`, no file; a version that looks different is left alone. With the timeline on, the log
says `boxes over the 3D view show after 15 ms instead of 250` when it worked. `MEMDC_GL_HOLE_DELAY=250` switches it off.
Tried in Solid Edge on the Mac: the size box opens much quicker.

## Typed digits that show late (`opengl-wrapper/ui_echo.h`)

A timeline of typing into the size box shows that Solid Edge handles and paints each digit in 2 to 7 ms. They still showed
late, so the time goes by between the window's pixels and the screen. winemac.drv has two buffers per window and hands them to
the window's layer in turn. Two flushes within one refresh of the screen hand over the buffer that is on the screen already;
macOS sees no change, and the new digit stays invisible until the next flush, such as the next blink of the caret. A digit
makes two or three: `EndPaint` flushes, and so does the end of the message queue after the caret was drawn. This follows from
the code of the installed Wine; typing is much better with
the change below in Solid Edge on the Mac, though the log cannot show what reaches the screen.

Once a window has been quiet for 20 ms after a paint, key or click, a thread of its own flushes it once more. While painting
goes on, it does so about every 60 ms. This applies to every window, toolbars and dialogs too. `MEMDC_GL_SHOW_AGAIN=0`
switches it off.

## The copy of the 3D view that nobody sees (`opengl-wrapper/ui_post.h`)

After each redraw `render.dll` reads the whole view back from the graphics card and paints it on the window with `BitBlt`
(`ENABLE_POST_BUFFER`). On the Mac the view is a layer above those pixels. Of the 17 to 22 ms that a changed highlight took in
the timeline, the read was 7.5 to 8.5 ms and the `BitBlt` 2.5 ms. The first copy of a view is made as before; later ones are
left out, and one follows when the message loop has had nothing to do for 150 ms. Until then, something that takes its
background from the window's own pixels sees the view as it was before. Tried in Solid Edge on
the Mac: no leftovers of old pictures were seen, and a mouse move with one redraw takes 8 ms instead of 18 (median of a run
before and one after, not the same movements). In that
run a sketch still made most of its copies: it draws with two contexts in turn, and only one was remembered. Now it is four, and
3 of the 648 redraws of the next run had a copy, instead of 143 of 1535.
`MEMDC_GL_VIEW_COPY_LATER=0` switches it off. With the timeline on, the log counts the copies left out.

## The first big tooltip (`opengl-wrapper/ui_warm.h`)

Solid Edge shows its enhanced tooltips with the web browser control, which is Gecko in Wine, on the UI thread. In the timelines
of 24 December the first page with a picture or video in a session took 200 to 350 ms, about 120 ms of it in one piece, and
later ones 50 to 150 ms. Longer entries in those logs (up to 833 ms) contain the start of a tool that was clicked meanwhile.
The wrapper now loads one tooltip page itself, in a window that is never shown, once the message loop has been running for 3 s
and mouse and keyboard have rested for 1 s, and closes it again. What Gecko started for it stays. In a test program on Linux
with Wine 9.0 the first page then takes 113 ms instead of 650 to 850 (that includes loading Gecko, which Solid Edge has often
done before). In Solid Edge on the Mac the page was ready after 278 ms; starting and closing it took 33 and 64 ms of the
interface's time while nobody was using it, and the tooltips looked fine. `MEMDC_GL_TOOLTIP_WARM=0` switches it off, and so do plain tooltips. With the
timeline on, the log has `tooltip page` lines.

## The command bar of a part command (`opengl-wrapper/ui_panel.h`)

When the distance of an Extrude goes to the other side of the sketch, `partDcx.dll` adds or removes a group (Thin Wall) and
the whole bar flickered. In a timeline of 24 December `control.dll` paints the bar at its old height, three times if a group is
added and with a scroll bar because it no longer fits. The message that resizes the window is only posted; it comes 40 ms
after the last of these paints, and everything is painted again. From the first change to the last paint it took 0.1 to 0.2 s.

Now the panel in the bar keeps its old picture (`WM_SETREDRAW`) from the first change until that message has been handled, and
is painted once. It ends as well when no message is waiting, and after 300 ms at the latest. `WM_SETREDRAW` makes the panel count as hidden, and
Solid Edge looks at that when it lays out the bar, so its modules get the answer they would get otherwise. This is for
`partDcx.dll` and `partDcxdm.dll` only. In a test program the bar is painted once at the new height instead of twice.
In Solid Edge on the Mac the bar is now painted once per change, mostly 30 to 110 ms after the first one. `MEMDC_GL_PANEL_HOLD=0` switches it off. With the timeline on, the log says
`command bar painted once`.

## The start page (`opengl-wrapper/ui_web.h`)

The page that Solid Edge opens with is a file of the installation, `HTMLDLGS\StartPageNew.html`, so there is nothing to cache.
What takes the time is Edge WebView2, which draws it: `jengine.dll` asks for the browser when its window is nearly done, and
only then `msedgewebview2.exe` starts. File times of one start on the Mac (24 December): 1.5 s
from the first sign of the browser to the page, without the time to draw it.

Two users of one browser folder in the same process share one browser. So a thread of the wrapper asks for it as soon as the
wrapper is loaded, with a view that is never shown, and lets go of it 5 s after `jengine.dll` has asked for its own. It
uses the same folder and language as `jengine.dll`; otherwise the browser is not shared. Test program on Linux with
Wine 11.23, the same WebView2 and Solid Edge's page: loaded 1.3 to 1.6 s after asking before, 0.5 to 0.7 s after.
`MEMDC_GL_WEB_EARLY=0` switches it off. With the timeline on, the log says when the early browser was ready and when Solid Edge
asked for it. In Solid Edge on the Mac the browser is ready 5 to 8 seconds before the page asks
for it, and the page comes up clearly sooner. `./opengl-wrapper/tests/run-ui-web-test.sh` runs the test program.

The Discover tab next to it is a page on Siemens' site and is loaded when it is clicked. It is not changed by this.

## Window messages in an open sketch (`opengl-wrapper/ui_ole.h`)

A sketch is an in-place active OLE object, and for as long as it is open `ole32.dll` keeps two message hooks on the thread of
the interface (`OleSetMenuDescriptor`). With such a hook Wine cannot call a window procedure directly: each `SendMessage`
makes four requests to another process, and so does each message that Windows calls send by themselves. In the timelines of
24 December a message took about 0.1 ms in a sketch and 0.01 to 0.02 ms outside, and starting Smart Dimension sends over 800.

The hooks only matter for a few menu messages of the main window. The wrapper keeps them out of Wine and calls the two hook
procedures itself for just those messages. In Solid Edge on the Mac sketching is quick with it: a layout of the command bar in a
sketch takes 12 to 35 ms instead of about 80, and Smart Dimension starts in 433 ms instead of 565. `MEMDC_GL_SKETCH_HOOKS=1` brings the hooks back.
With the timeline on, the log says `sketch opened without message hooks`.

## Small text in the list of found tools (`opengl-wrapper/ui_suggest.h`)

The list under "Type to find tools" is Wine's autocomplete in `shell32.dll`. It asks the box for its font with `WM_GETFONT`. The
box is a rich edit control (`RichEdit50W`), which answers 0 in Wine, so the list was drawn in the System font: small, bold and
not scaled for the screen. Now, each time the list is about to show, it gets a font made from the format of the text in the box,
rows of that height, and room for about 32 characters. A list whose edit control has a font of its own is left alone.
Checked with a test program on Linux with Wine 9.0 (`tests/ui_suggest_test.c`) and in Solid Edge on the Mac.
`MEMDC_GL_SUGGEST_FONT=0` switches it off. With the timeline on, the log says `list of found tools: 24 pixel font`.

## Not solved by this

- Creating the controls of a command bar when a tool starts: the largest part of the 160 to 430 ms that this takes, spread over
  hundreds of small steps. The bar is also laid out three times in a row then. Without the sketch hooks a layout takes 10 to
  35 ms, so skipping one would save little, and the intermediate ones set the size the next one starts from.
- Enhanced tooltips after the first: each takes 50 to 150 ms on the UI thread. `SE_ENHANCED_TOOLTIPS=0` gives plain ones.

## Timeline: `MEMDC_GL_TRACE_UI=1`

Off by default. Writes `ui` lines to `logs/start.log` for the UI thread: each message that took 5 ms or more or showed a
picture, how long it had waited in the queue, windows created or shown meanwhile, and idle work between messages. `@7` is a
call stack, printed in full once. A `calls` line sums up the window and text calls of a message of 30 ms or more. Nothing is suspended or sampled. Key presses appear without the key.
`box` lines give each time a child window of the 3D view shows, hides, moves or changes its size.
`handled` is the whole way of a key through the main loop, `all painted` the time until nothing was left to do after it.
`drawing` lines name the longest stretches between two OpenGL calls before a present.
