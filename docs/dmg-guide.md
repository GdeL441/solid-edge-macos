# Solid Edge 2026 Community Edition on macOS – App & DMG Guide

This guide explains how **Solid Edge 2026.app** and the optional DMG work under **MetalSharp Wine 17.0** (Wine 12.0-rc1 + MSync + Mullion + WineMetalGL 4.9.1).

## 1. Legal – Please Read First

- **Do not distribute the finished DMG publicly.** It contains the installed Solid Edge software and your personal Community Edition license file from Siemens. The Community Edition is free for private, non-commercial use only with your own registration at Siemens. Share the **scripts and documentation**, never the DMG.
- Wine (LGPL), MetalSharp Wine, Mullion/DXMT, WineMetalGL, nanosvg (zlib), and Selawik (OFL) are open source; custom patches inherit the licenses of the patched software.
- Microsoft WebView2 Runtime and Visual C++ Redistributable are installed from the original Microsoft installers.
- Solid Edge is a trademark of Siemens. This project is not affiliated with Siemens, Microsoft, or Apple.

## 2. How the App Works (Installed vs. Portable)

The app bundle is built **small** (launcher, Cocoa open-document delegate, wait window, icon, and uninstaller app) so macOS Gatekeeper verifies it quickly on first open. On first launch (or after an app update), `Contents/MacOS/launcher.sh` adopts the heavy contents (MetalSharp Wine 17.0 and the Windows prefix) from either:

- `~/Library/Application Support/SolidEdge2026/new` (created by `./setup.sh --app` or `./build-dmg.sh --app`), or
- `/Volumes/*/.solidedge-content` (inside the mounted DMG).

| | **Installed** (recommended) | **Portable** |
|---|---|---|
| MetalSharp Wine 17.0 | `Contents/Resources/MetalSharp-Wine-x86_64.app` | `Contents/Resources/MetalSharp-Wine-x86_64.app` |
| Windows prefix & settings | `~/Library/Application Support/SolidEdge2026/prefix` | `Contents/Resources/content/prefix` |
| `config.conf`, `start.log`, `status.txt` | `~/Library/Application Support/SolidEdge2026/` | `Contents/Resources/content/` |
| KeyShot's GPU programs, translated on this Mac | `~/Library/Application Support/SolidEdge2026/keyshot-gpu` | `Contents/Resources/content/keyshot-gpu` |
| Updating the app | Settings are preserved; Wine and graphics DLLs are updated | Resets the prefix |
| Uninstalling | `Uninstall Solid Edge.app` next to the app | Delete the app |

In both modes:
- `Documents`, `Desktop`, `Downloads`, `Music`, `Pictures`, and `Videos` inside the prefix are symlinked to your macOS folders. Drive `Z:` maps to `/`.
- The Windows profile name inside the template prefix is `user` (no Mac username or hostname is stored in the DMG).
- The chosen mode is saved in `Contents/Resources/mode.txt` (`SE_MODE=installed|portable` skips the prompt; legacy `modus.txt` is still read for upgrades).
- The app must reside in a writable directory (e.g., `/Applications`). Running directly from the DMG or App Translocation displays an alert asking you to drag it into Applications first.

## 3. Building the App & DMG

After `./setup.sh` has finished and `./start.sh` launches cleanly:

- **App only (`/Applications/Solid Edge 2026.app`):**
  ```bash
  ./build-dmg.sh --app
  ```
- **Personal DMG (`dist/SolidEdge2026-macOS.dmg`):**
  ```bash
  ./build-dmg.sh
  ```

`build-dmg.sh`:
1. Stops Wine and runs `./apply-config.sh` so the prefix carries the latest DLLs, Selawik fonts, Gecko 2.47.4, PDF printer, KeyShot configuration, and Retina defaults.
2. Compiles `app/SolidEdge2026.m` (native Cocoa delegate that handles Finder `odoc` double-click events cleanly) and copies `dock-name.dylib` (names of Solid Edge and KeyShot in the Dock, and KeyShot's dark background and window fix, built from `app/dock-name.c`), `dwrite.dll` (KeyShot's letters and window size) and `loader-names.sh` (makes copies of the Wine loader with those names at launch) to `Contents/Resources`.
3. Clones `runtime/MetalSharp-Wine-x86_64.app` and `prefix/` via APFS copy-on-write (`cp -cR`).
4. Strips temp files, caches, WebView2/Gecko user profiles, MRU lists, `KeyshotProcesses.txt`, Mac paths, hostnames, and personal identifiers (including the builder's configured name and organization) via `app/anonymize-prefix.py` (aborts if any residual personal data is found). `config.conf.default` also ships with blank `SE_USER_NAME` and `SE_ORGANIZATION`.
5. Packs KeyShot's GPU mode ([keyshot-gpu.md](keyshot-gpu.md)) without anything made from KeyShot, and stops if such a file is found. The launcher translates KeyShot's GPU programs on each Mac, into the data folder.
6. Writes `build-id.txt` and builds the DMG (`DMG_FORMAT=ULFO` by default; `ULMO` for smaller/slower LZMA).

## 4. Using the DMG on Another Mac

1. Drag **Solid Edge 2026** into **Applications**.
2. **Keep the DMG mounted** and open Solid Edge from Applications (first launch: right-click → **Open**).
3. Choose **Installed** or **Portable** in the setup prompt, then enter your own **Full Name** and optional **Organization** (e.g., university or company). MetalSharp Wine 17.0 (~4.7 GB) and the Windows environment (~17 GB) are copied from the DMG with live progress.
4. Once Solid Edge opens, you can eject the DMG.

## 5. Uninstalling (Installed Mode)

Run **Uninstall Solid Edge.app** (placed next to `Solid Edge 2026.app`). It shows the exact sizes, checks that Solid Edge is closed, and moves the app, `~/Library/Application Support/SolidEdge2026`, and itself to the Trash without touching your drawings in `Documents`, `Desktop`, or `Downloads`.

Non-interactive test mode: `SE_NO_PROMPT=1` (prints what would be removed without dialogs).

## 6. Architecture Inside the Bundle

```
Solid Edge 2026 (Windows, x86_64)
 ├─ UI: Direct2D ────────► custom d2d1.dll (Wine 11.21 + nanosvg + shared D3D device + caches/pools)
 │                           └─► Mullion (DXMT) D3D10/11/DXGI ──► Apple Metal
 ├─ 3D Viewport: OpenGL ─► opengl32.dll (opengl-wrapper) ──► wmgl_opengl32.dll (WineMetalGL 4.9.1) ──► Apple Metal
 ├─ Tooltips: mshtml ────► Wine Gecko 2.47.4
 ├─ Start Page: WebView2 ► Microsoft Edge WebView2 Runtime
 ├─ Rendering: KeyShot ──► KeyShot Studio 2025.1 (WineMetalGL 4.9.1 + DirectWrite HiDPI)
 │                           └─► GPU mode: keyshot-gpu (stand-ins for CUDA + OptiX) ──► Apple Metal
 └─ Runtime: MetalSharp Wine 17.0 (Wine 12.0-rc1 + MSync under Rosetta 2)
```

## 7. Troubleshooting

- **App refuses to launch from DMG / Downloads:** Move `Solid Edge 2026.app` to `/Applications` first.
- **Rosetta 2 missing:** Run `softwareupdate --install-rosetta`.
- **Logs:** Check `~/Library/Application Support/SolidEdge2026/start.log` (Installed) or `Contents/Resources/content/start.log` (Portable), or `logs/start.log` when running `./start.sh`.
- **Refresh config & DLLs:** Quit Solid Edge and run `./apply-config.sh`.
