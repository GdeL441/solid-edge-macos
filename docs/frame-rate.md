# Frames per second while the model moves

120 frames a second leave 8.3 ms for one frame. Nothing limits the 3D view to 60: vsync is off and WineMetalGL shows the newest
finished frame. What counts is how long Solid Edge's thread needs to describe a frame, and that grows with the number of parts and
faces in view, not with the resolution. Measured on an M4 Pro at 3024 x 1964, larger part, about 1200 draws and 15,500 OpenGL calls
per frame: the GPU is busy for 2.4 ms, WineMetalGL's core takes 4.3 ms (with its own timing on).

## What was slow

- **One question per draw.** Before each draw, `Visual.dll` asks which vertex buffer is bound (`GL_ARRAY_BUFFER_BINDING`), about
  1,100 times per frame. WineMetalGL collects calls that return nothing and passes them on many at a time, but a question has to
  leave Windows code at once. The wrapper sees every `glBindBuffer`, so it now answers this itself. `MEMDC_GL_QUERY_CACHE=0` asks
  the driver again. Test: `opengl-wrapper/tests/run-query-test.sh`.
- **The log.** `MEMDC_GL_TRACE_UI=1` read the clock at each traced call, over 5,000 times per frame, and in Wine each
  `QueryPerformanceCounter` is a system call. It now reads the processor's counter for these. Frame times in older logs are too long.

Measured in Solid Edge after these two (stats on, no trace): the same part went from about 75 to about 95 frames per second, light
views run at 120. The largest model, about 2,500 draws and 32,000 calls, takes 16 to 18.6 ms (54 to 62 per second), half of it in
WineMetalGL's core.

## OpenGL next to Solid Edge

Until then Solid Edge and WineMetalGL took turns on one thread, so their times added up. `opengl-wrapper/gl_thread.h` gives
WineMetalGL a thread of its own: Solid Edge's thread writes its calls into a queue and goes on, the second thread carries them out in
the same order. A call that returns something waits until the queue is empty, and so does `SwapBuffers`, so pictures do not come
later than before. How it works and what is copied is described at the top of that file.

- It changes one pointer of `winemetalgl.dll` in memory. It learns WineMetalGL's call numbers at the start and leaves everything as it
  was when something looks unfamiliar (a line in `logs/start.log` then says so).
- `MEMDC_GL_THREAD=0` turns it off. `MEMDC_GL_THREAD_LOG=1` writes per 120 frames: time per frame, time in OpenGL, how long and how
  often Solid Edge waited, and the numbers of the calls it waited for. A call that shows up there often is worth a closer look.
- Tests: `opengl-wrapper/tests/run-gl-thread-test.sh` compares pictures with the thread and without, and checks windows, contexts,
  a second drawing thread and the end of the process.
- In Linux Wine, with WineMetalGL's Windows half on top of Mesa's software OpenGL and an artificial 2.5 microseconds per draw, a
  frame of 2,500 draws went from 16.9 to 12.0 ms. 6,000 random pictures were the same with the thread and without. (At
  first about 1 in 1,500 differed. That was a fault in Mesa: after `glPopClientAttrib` it can go on reading the program's memory
  although a buffer is bound. `opengl-wrapper/tests/gl_pop_client_mesa.c` shows it without Wine or the wrapper. WineMetalGL 4.9.1
  sets its vertex input up again after that call.)
- Drafts are drawn into a bitmap in memory and each drawing is read back at once, so there the UI thread would only wait. They
  run on the UI thread as before (`glt_choose`). In the test a picture in memory took 2.8 ms without the thread, 3.9 ms through the
  queue and 2.8 ms this way (`gl_thread_life_test.exe memory`).
- Measured in Solid Edge, median per frame before and after: part with about 1,200 draws 10.5 to 9.1 ms (95 to 110 per second),
  largest model with about 2,500 draws 16.9 to 12.7 ms (59 to 79 per second). About 280 questions per frame (`glGetIntegerv`,
  `glIsTexture`, `glIsEnabled`, `glIsList`, `glGetDoublev`) still made Solid Edge wait for the queue.
- Without WineMetalGL's statistics the part takes 8.4 ms (120 per second) and the largest model 10.5 ms at best, of which 6.2 ms is
  waiting; OpenGL itself needs 8.2 ms. 4.0 of those 6.2 ms go to `glIsTexture`, asked 87 times and always answered with yes.
- So `gl_thread.h` remembers which textures and display lists exist, until they are deleted, `GL_MAX_LIGHTS` and `GL_MAX_CLIP_PLANES`
  (`glt_names`). "No" is never remembered. A call from another thread, a deleted context, `wglShareLists` and drawing without the
  queue empty the table. `MEMDC_GL_THREAD_ANSWERS=0` always asks. Test: `gl_thread_life_test.exe names`. In the artificial test
  above with 89 such questions, a frame went from 11.4 to 9.7 ms. In Solid Edge
  textures and lists alone gained nothing: 130 questions per frame were answered at once, but the same 6 ms of waiting for the
  largest model moved to the next question, `glGetIntegerv(GL_MAX_LIGHTS)`, 27 times per frame. That is why it is remembered too.
- With that too, fsb.asm (about 2,300 draws in view) took 9.2 ms at best (108 per second) and mostly 11 to 12 ms, with the depth
  copy of `MEMDC_GL_KEEP_DEPTH` in the build and its log on. Before it was 10.5 ms at best with about 2,400 draws, so the gain is
  small and not certain. Still 5.4 ms of that is waiting, now at `glGetIntegerv(GL_STENCIL_WRITEMASK)`. After the model is drawn come some 130
  questions about changing state, `glGetError` among them. Keeping one more answer only moves the waiting to the next one, and
  following all that state would risk wrong pictures, so this was left as it is.

## Measuring

`WINEMETALGL_STATS=1 WINEMETALGL_LOG_FILE="$PWD/logs/frames.log" ./start.sh` writes one line per frame (interval, time in OpenGL,
GPU time) and the most expensive commands every 60 frames. Leave `MEMDC_GL_TRACE_UI` out for this.
