# Thread Flood, CPU Load, and Hangs in Edge.exe (As of 2026-11-02)

## Summary

- **Cause:** Codejock ToolkitPro rasterizes each SVG icon individually and creates a **new Direct2D factory** every time:
  Factory → WIC render target → `CreateSvgDocument` → draw → release everything. At startup, that is 204 icons. Wine's
  d2d1 creates **a separate D3D10 device per factory**. With DXVK 1.10.3, this device is **never released** because a
  reference cycle via `SwapDeviceContextState` keeps it alive. Each device retains 10 threads and around 220 MB of
  graphics memory.
- **Consequence:** After startup, Edge.exe has 2,058 threads, 2,040 of them from DXVK (204 devices), and a memory
  footprint of **48 GB** on a Mac with 18 GB RAM. Every Backstage menu, every new document, and every new environment
  adds more devices, pushing a session past 3,100 threads.
- **Fix:** a custom-built `d2d1.dll` (Wine 11.21 + SVG patch + new patch 0002). Factories on a thread share **one** D3D
  device, which stays cached. This is joined by a cache for shader compilation, the release order directly in source
  code, and statistics.
- **Result:** 2,058 → **29 threads**, 48 GB → **1.7 GB** footprint. The time for the 204 icons on the UI thread drops
  from 12.5 s to **2.7 s**, and startup load ends after ~31 s instead of ~51 s. Ribbon, icons, and 3D view continue to
  work unchanged.
- **Hangs:** Not reproduced in the measurement runs. Most likely they are related to **memory pressure** from the device
  avalanche (compressor/swap), not to the thread count itself (see Section 5).

## 1. Measurement Setup

- Launch as usual in the project: `MESA_WRAPPER=1 MESA_DIR=runtime/mesa-22.0.3-p SE_TESTDATEI='…\Training\block.par'
  ./mesa-test.sh zink …` (Mesa 22.0.3 Zink + opengl32 wrapper, DXVK-macOS 1.10.3 async).
- Threads: `ps -M -p <pid> | wc -l` every 2 s. Thread names: `sample <pid> 1`, the `Thread_…: <name>` lines.
  The stacks themselves are not symbolicated under Rosetta ("unknown binary").
- Memory: `footprint -p <pid>`, `top -l 1 -pid <pid> -stats mem,cmprs,th`, `vm_stat`.
- Activity (always `methode: post`, user's mouse cursor untouched): 20 clicks on the ribbon tabs, each with a window
  screenshot (measured as response time), hover over 13 ribbon icons, 8× "Rotate model" via COM (`rotate view 45°`).
  Plus Backstage ("File") and new documents (Sheet Metal, Assembly).
- Statistics in the new d2d1: `WINEDEBUG_EXTRA=+d2dstat` (with `+timestamp` for timings). It logs factories, D3D devices,
  ID2D1Devices, DC/WIC/HWND render targets, SVG documents, and shader compilations, each with running totals and the D3D
  device reference count at key points.
- Measurement scripts (scratch, not in repo): `monitor.sh`, `lauf.sh`, `bench.sh`, `icons.py`, `threadlast.c`.

Runs: **A** = previous DLL (`downloads/se-wine-fixes/d2d1.fixed.dll`), **B** = new DLL with `D2D1_SHARED_DEVICE=0`
(Wine behavior: one device per factory), **C/D** = new DLL with default settings (D = final build from `d2d1-build/`).

## 2. Finding: Threads and Thread Types

Before (Run A, previous d2d1):

| Time | Threads | Cumulative CPU time |
|---|---|---|
| 15 s | 360 | 0:27 |
| 30 s | 1,445 | 1:24 |
| 45 s | 2,069 | 1:53 |
| 60 s / 90 s (idle, 0% CPU) | 2,063 / 2,058 | 2:06 / 2:08 |
| after 20 tab switches | 2,109 (temporary) | 2:13 |
| after hover / 8× rotate | 2,060 / 2,062 | 2:15 / 2:24 |

Thread types at idle (`sample`): **1,428 `dxvk-shader`, 204 `dxvk-submit`, 204 `dxvk-queue`, 204 `dxvk-cs`**,
~16 unnamed (Wine main threads, Solid Edge, Mesa/Zink), 1 each of `wine_rpcrt4_server`, `wine_threadpool_worker`,
`com.apple.NSEventThread`, `com.apple.rosetta.exceptionserver`.

- Each DXVK device adds 10 threads: CS thread, submit and queue threads, plus 7 state-cache workers
  (DXVK log: "Using 7 compiler threads" on 12 cores). 204 devices yield exactly 2,040 threads.
- The remaining ~18 threads belong to Wine, Solid Edge, Mesa/Zink, and MoltenVK. They stay constant across all runs.
- Briefly 60–90 additional **`wine_threadpool_worker`**: Wine's threadpool during COM/RPC (including the measurement
  bridge) and document switches. They exit on their own after a short idle period and are not a leak.
- Who creates the devices? A relay trace shows 204× `d3d10_1.D3D10CreateDevice1`, all from d2d1
  (`d2d_factory_get_device`, return address d2d1+0x241a3) and all on UI thread 016c. The DXVK logs contain 204×
  `D3D11CoreCreateDevice` with feature level 10_0.
- Tab switches, hover, and rotation create no new devices because all ribbon icons are rasterized at startup. New
  devices are created on Backstage ("File", +1), new Sheet Metal part (+4), Assembly (+22), and further environments and
  dialogs. This is how a session grows to over 3,100 threads.

## 3. Cause (Established)

### 3.1 Codejock: One Factory per SVG Icon

Run B's statistics show the exact same sequence for each of the 204 icons, all factories of type
`D2D1_FACTORY_TYPE_SINGLE_THREADED` and all on thread 016c:

```
factory+ → d3d_device+ → d2d_device+ → wic_rt+ → svg_doc+ → (draw, EndDraw/Present) → svg_doc- → factory- → d2d_device- → wic_rt-
```

Totals after startup: **204 created and 204 released** each for factory, ID2D1Device, WIC render target, and SVG
document. Thus there is **no** reference leak in d2d1: neither in the DC/WIC render target, nor in the SVG patch, nor in
the release-order patch.
Counter-check with d2d1 without the SVG patch (`d2d1.dll.vor-svg`): **18 threads**, not a single DXVK device. Without a
working `CreateSvgDocument`, Codejock does not take this path at all. Thus the SVG patch does not cause the problem; it
only unlocks the code path.

Incidental finding: Solid Edge / ToolkitPro resolves `D2D1CreateFactory` by **ordinal 1**. A d2d1 with differently
numbered exports crashes immediately (`D2D1ComputeMaximumScaleFactor(NULL)`). The build therefore assigns ordinals in
the order of the `.spec` file, just like Wine.

### 3.2 Wine d2d1: One D3D Device per Factory

`dlls/d2d1/factory.c`, `d2d_factory_get_device()`: Every factory calls `D3D10CreateDevice1()` on its first DC, WIC, or
HWND render target and keeps the device until its own release. On Windows, a factory costs almost nothing. Under Wine
with DXVK, it means a full Vulkan device (MoltenVK/Metal) every time, complete with threads, memory allocations, and
shader compilation.

### 3.3 DXVK 1.10.3: Reference Cycle, Device Is Never Destroyed

Reference count of the D3D device in Run B, from the statistics:

| Point | Count |
|---|---|
| after `D3D10CreateDevice1` | 1 |
| after building WIC render target (+1 diagnostic ref) | 23 (or 24) |
| at Present | 28 |
| factory releases its ref | 2 (of which 1 diagnostic) |
| **after all d2d1 releases incl. diagnostic ref** | **1** (204 of 204) |

The final reference comes from DXVK itself. In `src/d3d11/d3d11_context_imm.cpp` (v1.10.3), the immediate context
holds the last set `ID3DDeviceContextState` as a public COM reference:

```cpp
Com<D3D11DeviceContextState> m_stateObject;          // d3d11_context_imm.h, v1.10.3
…
Com<D3D11DeviceContextState> oldState = std::move(m_stateObject);
…
m_stateObject = newState;                            // SwapDeviceContextState()
```

`D3D11DeviceContextState` is a `D3D11DeviceChild`. Its first public reference increments the **device's** refcount
(`GetParentInterface()->AddRef()`). However, the immediate context belongs to the device, creating the cycle
device → context → state object → device. Wine's d2d1 calls `SwapDeviceContextState` on every draw operation
(`d2d_device_context_draw`). The device therefore always remains alive. In current DXVK this is fixed:
`Com<D3D11DeviceContextState, false> m_stateObject` is a private reference there. However, DXVK-macOS is on 1.10.3.

Wine's own d3d11 (wined3d) was not repeated as a counter-check: on Mac it only provides feature level 9_3, so d2d1
already fails during device creation (README, graphics test log). The cycle is unambiguously established in the DXVK
source code.

### 3.4 Cost of a Leftover Device

- 10 threads, zero CPU load at idle.
- **~220 MB graphics memory** (DXVK memory allocations via MoltenVK/Metal; on Apple Silicon this is regular RAM).
  `footprint`: old d2d1 **48 GB** (IOAccelerator 38 GB, "Owned physical footprint (graphics)" 7 GB), new d2d1
  **1.7 GB**. With the old DLL, the memory compressor held around 3.1M pages (16 KB, ≈ 50 GB uncompressed) more than
  without Solid Edge; with the new one ≈ 70,000 pages (≈ 1.1 GB). Edge.exe itself: 1,668 MB compressed (old) vs. 633 MB
  (new). Swap was 4.6 out of 5 GB used with the old DLL.
- Per icon, a new Vulkan device plus compiling the d2d1 shaders: **61 ms** per icon on the UI thread (median 48 ms, peak
  1.2 s), totaling 12.5 s at startup. Run B already has the shader cache here. The original DLL additionally recompiles
  the HLSL shaders on every ID2D1Device and is rather slower.

## 4. Fix

Custom `d2d1.dll`, built from Wine 11.21 sources (`d2d1-build/build.sh`, mingw-w64, without the Wine build system).
It contains:

1. `0001-d2d1-implement-svg-documents-with-nanosvg.patch` (unchanged, from `downloads/se-wine-fixes/`).
2. **`d2d1-build/patches/0002-d2d1-geteiltes-d3d-geraet.patch`**:
   - **One D3D device per thread** (`dlls/d2d1/shared.c`): `d2d_factory_get_device()` queries a cache keyed by the
     caller's thread ID. The cache holds its own reference so the device survives the "create factory, one icon, release
     everything" pattern. Everything a thread does with D2D runs sequentially anyway. Factories on different threads
     keep separate devices. **Multi-threaded factories** keep their own device as before, because their render targets
     only take their own factory's lock. When a thread exits, an FLS callback (`FlsAlloc`) releases its cache reference:
     it only unlinks the entry; the actual release runs later in the threadpool. `DllMain` does not touch the cache. If a
     device has been removed (`GetDeviceRemovedReason`), a new one is created. Locking rules see Section 8.
   - **Shader cache:** d2d1's constant HLSL shaders (6 of them) are compiled once per process with `D3DCompile` instead
     of on every ID2D1Device (i.e., every render target).
   - **Release order in the WIC render target** (DXGI surface before inner render target) now in source code. This makes
     the byte patch `patches/patch-d2d1.py` unnecessary for this DLL.
   - **Statistics** `WINEDEBUG=+d2dstat` (no output without the channel, no extra references).
   - Switch `D2D1_SHARED_DEVICE` (env): `thread` (default), `process` (one device for all single-threaded factories),
     `0` (Wine behavior, for comparisons only).

Why not fix DXVK? Even without the cycle, each icon would create and destroy a Vulkan device along with threads and
memory allocations, around 60 ms per icon. A shared, persistent device is the faster approach anyway. Rebuilding
DXVK-macOS would be involved. Also, DXVK options (`dxvk.numCompilerThreads`, `dxvk.enableStateCache`) only reduce the
threads per device, not the number of devices or their memory. That was skipped. One residual cycle remains: the single
shared device per thread is never destroyed. This is intentional and has no downside.

Limitation: A single-threaded factory may only use its objects sequentially. If a program created factories on thread A
and then used them **simultaneously** on two other threads, those would share a device. Solid Edge does not do this
(all 204 + 27 factories on thread 016c). Emergency fallback: `D2D1_SHARED_DEVICE=0`.

## 5. Before/After Measurements

| | A: old d2d1 | B: new, `D2D1_SHARED_DEVICE=0` | D: new (default) |
|---|---|---|---|
| Threads after 15 / 30 / 45 s | 360 / 1,445 / 2,069 | 524 / 1,763 / 2,144 | 116 / 124 / **30** |
| Threads at idle (60–90 s) | 2,058 | 2,059 | **29** |
| DXVK devices | 204 | 204 | **1** |
| Threads after tab switches, hover, and 8× rotate | 2,062 | 2,062 | **31** |
| Footprint after startup | 48 GB | – | **1.76 GB** |
| after Backstage, Sheet Metal, and Assembly (+27 factories) | extrapolated +27 devices ≈ +270 threads, +6 GB | – | still 1 device, 2.0 GB |
| Time for 204 icons on UI thread | ≥ 12.5 s | 12.5 s (61 ms/icon) | **2.7 s (13 ms/icon)** |
| Startup load (CPU > 5%) ends after | 51 s | 49 s | **31 s** |
| CPU time until idle | 2:08 min | 2:05 min | 1:56 min |
| Window screenshot after tab click, mean / max | 0.26 / 0.42 s | 0.24 / 0.30 s | 0.25 / 0.31 s |
| COM "rotate 45°", mean | 2.83 s | 2.68 s | 2.69 s |

- The **CPU spikes at startup** (6–8 cores) remain, total CPU time barely drops. That load comes from Solid Edge's own
  startup (Rosetta-translated code, .NET, DLL loading), not from Direct2D/DXVK. With the fix, it simply finishes
  sooner. At idle, CPU load is 0% in all runs.
- Response times for tab switches, window screenshots, and COM stay the same: those actions do not create devices.
  What was previously expensive was everything that rasterizes new icons (startup, Backstage, new environments and
  documents).

### Classifying Hangs

No hang occurred in any measurement run. Assessment:

- **Thread count by itself: negligible impact.** Microbenchmark `threadlast.exe` in the same prefix, with 30 vs. 2,100
  idle threads:

  | Operation | 30 threads | 2,100 threads |
  |---|---|---|
  | Create + exit thread | 0.21 ms | 0.34 ms |
  | Load + unload DLL | 0.49 ms | 0.51 ms |
  | Allocate, execute, free executable memory | 0.014 ms | 0.039 ms |
  | Rewrite and execute code | 0.008 ms | 0.034 ms |
  | Suspend and resume all threads | 1.2 ms | 98 ms |
  | Thread list (Toolhelp) | 3.5 ms | 76 ms |

  That is not enough for hangs lasting over a minute.
- **Memory pressure: very likely.** With the old DLL, Edge.exe takes 48 GB footprint on 18 GB RAM; in a session with
  3,100 threads (≈ 310 devices) even around 70 GB. Most of it sits compressed in the compressor, and swap was nearly
  full. When Solid Edge touches paged-out or compressed pages (Metal residency when submitting command buffers, GC,
  window switches), the UI thread stalls until the system brings the pages back. COM calls and window captures run on
  the same UI thread and also stop responding during that time. On top of that, rasterizing new icons takes 60 ms to
  1.2 s per device, all on the UI thread. The fix eliminates both.
- **If a hang still occurs** (with the new DLL): record while it happens:

  ```bash
  P=$(pgrep -f 'Program/Edge\.exe' | head -1)
  sample $P 5 -file ~/Desktop/haenger-sample.txt
  sudo spindump $P 10 -file ~/Desktop/haenger-spindump.txt   # optional, requires password
  footprint -p $P | head -20; vm_stat; sysctl vm.swapusage
  ps -M -p $P | wc -l
  ```

  Rosetta stacks are not symbolicated in `sample`. However, the native wait points (`semaphore_wait`, `psynch`,
  `IOAccelerator`) and memory stats are informative.

## 6. Installation

```bash
./mesa-test.sh stopp               # quit Solid Edge
./d2d1-build/build.sh --install    # builds d2d1-build/out/d2d1.dll and copies it to prefix/…/system32/d2d1.dll
```

- The script downloads `downloads/wine-11.21.tar.xz` (~47 MB, SHA-256 verified) once and, if needed, the nanosvg headers
  (`downloads/se-wine-fixes/third_party/nanosvg/`). It requires `brew install mingw-w64` and builds in ~25 s.
- The previous DLL is kept as `system32/d2d1.dll.vor-geteilt`. **Rollback:** copy this file back (or
  `downloads/se-wine-fixes/d2d1.fixed.dll`).
- **`install.sh` (updated):** If `d2d1-build/out/d2d1.dll` is present, it copies it directly to `system32`. Otherwise
  the previous path applies (`patch-d2d1.py` on `downloads/se-wine-fixes/d2d1.dll` or Wine's d2d1). The byte patch
  would not match the new DLL and is not needed for it either. The DLL overrides (`d2d1=native`) remain unchanged.
  `env.sh` is unchanged. The DMG picks up the DLL along with the prefix.
- Verify: `WINEDEBUG_EXTRA=+d2dstat ./mesa-test.sh zink 60`, then in the log
  `grep -c 'd3d_device+' logs/mesa-zink-*.log` → 1 (previously 204), and `ps -M -p <pid> | wc -l` → ~30.

## 7. Files

| Path | Contents |
|---|---|
| `d2d1-build/build.sh` | build and installation of d2d1 |
| `d2d1-build/patches/0002-d2d1-geteiltes-d3d-geraet.patch` | shared device, shader cache, release order, statistics (new file `shared.c`) |
| `d2d1-build/out/d2d1.dll` | built DLL (installed in system32) |
| `downloads/wine-11.21.tar.xz` | Wine sources (only `include/`, `dlls/d2d1`, `libs/uuid`, `libs/dxguid` are used) |
| `downloads/se-wine-fixes/third_party/nanosvg/` | nanosvg headers (zlib license) from solid-edge-wine-fixes |
| `install.sh` | prefers the custom DLL (see above) |

## 8. Addendum: Deadlock on First Launch (Fixed on 2026-11-02)

**Bug in the first version of Patch 0002:** On the first launch of an environment freshly copied from the DMG, Solid
Edge froze at the splash window with 0% CPU. The log (`err+all`) shows a lock-order deadlock (ABBA):

- Thread 0024 held `d2d_shared_cs` and created the D3D device **under that lock** (`D3D10CreateDevice1` → DXVK loads
  modules and starts threads). For that it needed `loader_section`.
- Thread 01b0 was exiting at the same time. Thus it held `loader_section` and called thread-device cleanup in d2d1's
  `DllMain(DLL_THREAD_DETACH)`. For that it needed `d2d_shared_cs`.
- Afterward, eight more threads waited on `loader_section`. On first launch, more happens concurrently (WebView2, .NET,
  empty caches), which is why it triggered there.

**Reproduced:** `d2dstress.exe` (scratch) spawns short-lived threads that simultaneously create factories and WIC render
targets. In parallel, other threads load and unload DLLs and start/exit threads. With the old DLL, the test hangs in
round 0; the log shows the same chain (`d2d_shared_cs` ↔ `loader_section`).

**Fix (included in Patch 0002), rules:**

1. `DllMain` is identical to Wine again (`DLL_PROCESS_ATTACH` only), with no custom locks and no releases.
2. Under `d2d_shared_cs`, only list work happens: compare keys, insert/unlink, `AddRef`. Creating a device (including
   the `GetDeviceRemovedReason` check) runs **without** a lock. Afterward the device is inserted under the lock. If
   another thread won (only in `process` mode), the extra device is released outside the lock.
3. Thread exit is handled by an FLS callback. ntdll invokes FLS callbacks in `LdrShutdownThread` **before** acquiring
   `loader_section` (`RtlProcessFlsData`, verified in `dlls/ntdll/loader.c` of Wine 11.21). The callback only unlinks
   the entry. `Release` runs via `TrySubmitThreadpoolCallback`, outside any lock.

Thus no thread ever holds both locks at the same time, in either order.

**Tests after the fix:**

| Test | Result |
|---|---|
| `d2dstress.exe 3 4`, old DLL | **hangs** in round 0 (30× "wait timed out") |
| `d2dstress.exe 3 4` and 5× `4 6`, new DLL | all finished in 3–6 s, 12 and 24 devices created and all 12 and 24 released via FLS/threadpool, 0 timeouts |
| First launch from freshly copied DMG environment (3×, `dmgtest3`–`dmgtest5`, new DLL installed before launch) | launched every time, 198 icons, **1** D3D device, 25–26 threads, footprint 1.26 GB, 0 timeouts |
| Development prefix with block.par and activity | idle 28–31 threads, 1 device, 1.76 GB, 204 icons in 2.3 s (11 ms per icon), 0 timeouts |

Note on the DMG: It still contains the DLL **with** the deadlock. It must be rebuilt with `build-dmg.sh` after
`./d2d1-build/build.sh --install` has placed the new DLL into the prefix.
