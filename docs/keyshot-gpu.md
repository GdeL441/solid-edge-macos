# KeyShot on the Mac's GPU

KeyShot 2025.1 renders on a GPU only through NVIDIA's CUDA and OptiX, which do not exist on a Mac. `keyshot-gpu/` holds stand-ins for those libraries that do the same work with Apple's Metal. KeyShot then shows its **GPU** button, and the 3D view, renders and **Denoise** run on the Mac's GPU.

## Switch it off

It is on by default. For one start: `SE_KEYSHOT_GPU=0 ./start.sh`. For good: add the line `SE_KEYSHOT_GPU=0` to `config.conf`. Off means as before: no GPU button, and KeyShot does not look for an NVIDIA card. The change is made at the next `./start.sh` or `./apply-config.sh`, with Solid Edge and KeyShot closed.

In the app in `/Applications`, the same line goes into `~/Library/Application Support/SolidEdge2026/config.conf`, and the change is made the next time you open Solid Edge.

## Requirements

- **macOS 15 or newer.** Metal's residency sets and math mode, which the stand-ins use, exist since macOS 15, and the Wine runtime needs macOS 15 too. Intel's denoiser needs only macOS 13.
- **Any Apple Silicon Mac, M1 or newer.** Ray tracing hardware starts with M3. M1 and M2 do that work in ordinary GPU code, so expect them to be clearly slower. Intel Macs do not work.
- **KeyShot 2025.1 (14.0.1.2)**, the version that comes with Solid Edge 2026.
- The path of this folder has only plain ASCII letters.

Tested on: M4 Pro, 48 GB, macOS 27.3.1 only. Other M chips and macOS 15 and 26 should work, but have not been tested.

When something is missing, `apply-config.sh` says so, GPU mode stays off and KeyShot renders on the CPU. The library checks macOS and the GPU once more when KeyShot starts, in case the folder was moved to another Mac.

## How it works

- `setup.sh` builds the stand-ins (`keyshot-gpu/build.sh`) and downloads Intel's Open Image Denoise 2.5.0 (SHA-256 checked). Without Intel's library, KeyShot's own denoiser does the work on the CPU.
- `apply-config.sh` runs `keyshot-gpu/prepare.sh`, which translates the GPU programs of the installed KeyShot from NVIDIA's language to Metal (about 10 seconds, once). That needs only `python3`; macOS compiles the result when KeyShot uses it.
- `apply-config.sh` then puts five libraries in the Wine runtime (`cudart64_12`, `curand64_10`, `nvcuda`, `nvoptix`, `OpenImageDenoise`), two of them also in `system32`, and switches them on for `keyshot.exe` only. KeyShot's own files are not changed.
- KeyShot's final denoising ("Applying image styles") uses a method of its own that takes long on the CPU. Here Intel's standard method runs once on the GPU instead. In a test picture of 1920 x 1080, 0.06 % of the pixels differed by more than 10 of 255, with no visible difference.

## In the app and the DMG

The app holds only our own libraries, the translator, and Intel's denoiser with its licences, in `Contents/Resources/keyshot-gpu-files`. When Solid Edge starts, the launcher copies them once per app version to `~/Library/Application Support/SolidEdge2026/keyshot-gpu` (portable mode: next to the Windows drive) and translates KeyShot's GPU programs there. An interrupted translation starts again the next time. If anything goes wrong, `start.log` says why, KeyShot renders on the CPU and Solid Edge starts as before.

The translation needs Apple's `python3` (Command Line Tools), which the app needs anyway to apply its settings.

`build-dmg.sh` stops if the app or DMG would contain programs taken from KeyShot or translated from it, a copy of its denoiser library, saved passes or logs. It switches GPU mode off in this folder while it copies the Windows drive; the next `./start.sh` or `./apply-config.sh` switches it on again.

## Measured on an Apple M4 Pro

| What | Time |
|---|---|
| Render, 7680 x 4320, 64 samples, small assembly, no Denoise | 45 s |
| The same with a slower setting, since taken back: without / with Denoise | 57 s / about the same |
| One pass of that assembly at 1920 x 1080 | 34 ms |
| Final denoising at 1920 x 1080: KeyShot's own on the CPU / GPU | 6.8 s / 0.1 s (first time after KeyShot starts: about 5 to 7 s) |
| Final denoising at 7680 x 4320 on the GPU | 1.3 to 3.4 s |

Since the 45 s render, KeyShot no longer waits for a pass to end before it goes on with its own work. That should save some seconds more, but has not been measured in a full render yet.

## Not supported

- Motion blur: only the first position is used.
- KeyShot's removal of single bright pixels before denoising.
- Textures that are marked as sRGB are not converted.
- Several materials within one shape: only the first is used.
- An app from the DMG on another Mac, when macOS has put its files in quarantine (after a download or AirDrop). The launcher then leaves GPU mode off and says so in `start.log`.

The stand-ins write such cases to KeyShot's error output, in lines that start with `ksgpu:`.

Not tested: renders that need more memory than the Mac has free.

## Settings for tests

As environment variables or as text values in `HKCU\Software\KeyShotGpu` (switching GPU mode off removes them):

| Setting | Effect |
|---|---|
| `KSGPU_LOG=1` | Logs every call; `2` also copies |
| `KSGPU_FINAL_OWN=1` | KeyShot's own final denoising, on the CPU |
| `KSGPU_DENOISE_CPU=1` | All denoising on the CPU |
| `KSGPU_DENOISE=4` | Quality of Denoise in the 3D view: 4 fast, 5 balanced, 6 high (default) |
| `KSGPU_TOGETHER=1` | KeyShot waits for every pass |
| `KSGPU_TIMES=1` | Writes the time of every call to `keyshot-gpu/out/times-<process>.txt`, for `tools/times.py` |
| `KSGPU_CAPTURE=1` | Saves the first 20 passes to a file, for `tools/replay.m` |

## Test

`./keyshot-gpu/build.sh && ./keyshot-gpu/tests/run-gpu-test.sh` renders a small scene of our own the way KeyShot does and compares every pixel with the picture it must be.

## Licences

`keyshot-gpu/` contains no KeyShot code. The translated programs, a copy of KeyShot's denoiser library and saved passes are made on each Mac from the installed KeyShot. They stay in `keyshot-gpu/out/` (for the app: in `~/Library/Application Support/SolidEdge2026/keyshot-gpu/`) and are never in git, the app or the DMG: KeyShot's licence does not allow passing them on. Intel's Open Image Denoise is under the Apache License 2.0; its licence and notices are in `keyshot-gpu/out/oidn/doc/`, and in the app in `keyshot-gpu-files/out/oidn/doc/`.
