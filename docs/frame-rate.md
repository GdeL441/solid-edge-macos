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

## Measuring

`WINEMETALGL_STATS=1 WINEMETALGL_LOG_FILE="$PWD/logs/frames.log" ./start.sh` writes one line per frame (interval, time in OpenGL,
GPU time) and the most expensive commands every 60 frames. Leave `MEMDC_GL_TRACE_UI` out for this.
