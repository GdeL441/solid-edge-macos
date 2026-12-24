# Trackpad gestures in 3D views and drafts

| Gesture over a 3D view | Effect | Switch |
|---|---|---|
| two fingers | pan | `MEMDC_GL_TRACKPAD_TWO=pan\|turn\|0` |
| pinch | zoom at the pointer | |
| three fingers | turn (what dragging with the middle button does in Solid Edge) | `MEMDC_GL_TRACKPAD_THREE=turn\|pan\|0` |
| Option + two fingers | turn, or pan if two fingers turn | |

`MEMDC_GL_TRACKPAD=0` switches everything off. `0` for two fingers gives back the zoom that winemac.drv makes of them.

A mouse is not affected: wheel, middle button, Shift + middle button. The exception is Apple's Magic Mouse, whose surface sends the
same events as a trackpad, so a swipe on it pans too. Scrolling in lists, panels and web pages is left as winemac.drv and Solid Edge
do it.

On the sheet of a draft two fingers pan and a pinch zooms too. There is nothing to turn, so Option changes nothing and three fingers
are left to macOS.

macOS's three-finger drag (Accessibility > Pointer Control > Trackpad Options) can stay on. Over a 3D view three fingers turn the model
instead, everywhere else they drag as before. In the 3D view, click and drag with one finger draws selection boxes and moves handles.
`MEMDC_GL_TRACKPAD_THREE=0` gives three fingers back to macOS there too. Other three-finger gestures of macOS (Mission Control) must be
on four fingers or off. The Middle Click app must not run, or both react.

## How it works

winemac.drv turns every scroll event into wheel messages and drops pinches and touches. `ui_pad_mac.c` replaces its
`-[WineApplicationController handleEvent:]` in memory. No macOS permission is needed, since only events that Solid Edge gets anyway are
read, and no extra file has to be installed.

1. **Main thread of macOS** (`ui_pad_mac.c`): decides at the first event of a gesture whether it is over a 3D view, then adds up the
   movement. Windows knows nothing about this thread, so this file may not call Windows or the C library. It is a separate file also
   because GCC 13 crashes when functions with macOS's calling convention share one with `memdc_gl.c`.
2. **A thread of its own** (`ui_pad.h`) answers that question with `WindowFromPoint` and wakes the thread of the view. It gets into
   macOS code through Wine's own `__wine_unix_call_dispatcher`. `dlsym` and winemac.so's `retina_on` and `macdrv_desktop_offset` are
   read from winemac.so's symbol table. If one is missing, the gestures stay off and Solid Edge runs as before.
3. **Thread of the view**: the view gets a turn of the wheel, because that starts Solid Edge's fast display and ends it after a pause,
   also in the middle of a command. `view.dvx` hands it to `JDisplayWindowProc` in `Visual.dll`. After that call the camera is put back
   and moved with Solid Edge's own `tagGCamera::Orient` (pan) or `Zoom`. Turning is a drag with the middle button, sent to the view alone.

The trackpad reports about 120 times a second, while a frame of a large part takes 12 ms or more. Giving each frame all that has
arrived made one frame move by one report and the next by two, which looked jittery. `ui_pad_where` therefore works out where the fingers
were 8.5 ms before the frame, between two reports. In the test this brings the unevenness from 33 % to 2 %. The refresh of the toolbars
(about 25 ms, see [ui-idle.md](ui-idle.md)) waits until the fingers rest.

With macOS's three-finger drag on, the left button goes down before the touches arrive as events. So the number of fingers comes from
macOS's MultitouchSupport library, as in the Middle Click app; that needs no permission. If at least three touch over a 3D view, that
press, the drag and the release are kept from Windows. The library also reports fingers that hover or were just lifted, for
example those of a pan a moment ago, so only contacts that touch count. The press can arrive late, so it is compared with the time at
which three fingers last touched. A press that goes to Windows with more than one contact leaves a line in `logs/start.log`.

A 3D view is recognised by its window class. Waiting until `view.dvx` asks about a message of the window made the first gesture after
opening a file go to Windows, where a three-finger drag draws a selection box.

Fractions of a pixel are kept, so slow movements are not lost. The momentum after lifting the fingers is ignored: the model stops.

The sheet of a draft (`sheetvw.dvx`) works the same way: its wheel calls `Zoom` of `JSheetView::IJViewManipPaperImp` with steps of 1.25
and 0.8. That entry of the interface is replaced; for a gesture it calls Solid Edge's `Zoom` with the movement of the fingers.
Panning is done with `Zoom` too: out to half at one point and back at another, before anything is drawn. `Pan` of the same interface
shifts the picture on the screen and draws only the edges that come into view; done for every frame that did not look smooth.
The three functions are found by the names in their error messages, not by address.

## Tests

`opengl-wrapper/tests/run-ui-idle-test.sh` runs `ui_pad_test.exe`, which plays the main thread of macOS and Solid Edge's camera.
`MEMDC_GL_TRACE_UI=1 ./start.sh` writes `ui   trackpad:` lines to `logs/start.log`: whether the gestures are on, and over which window
each one started, and one line for each step of a sheet.
