# Solid Edge 2026 Community Edition on Mac – Guide

This guide explains how to run **Siemens Solid Edge 2026 Community Edition** on an Apple Silicon Mac
(M1–M4) as a regular **“Solid Edge 2026.app”** — with **a single Terminal command**, without a virtual
machine, and with **GPU acceleration** for both the UI and the 3D viewport. Optionally, you can build a DMG
for your other Macs.

It is based on [cryinkfly/Solid-Edge-on-Linux](https://codeberg.org/cryinkfly/Solid-Edge-on-Linux) (Wine prefix,
`winetricks win11`, original installer) and the Linux fixes from
[JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes). On macOS, a few
additional issues arise that do not exist on Linux — mainly around graphics. The solutions are described
step by step here, and the corresponding scripts and patches are in this repository.

> **Tested:** MacBook Pro M3 Pro, 18 GB RAM, macOS 26, Solid Edge 2026 Community (Build 2510, Version
> 226.00.01.04). Parts, sketches, extrusion, dimensions, assemblies, and sheet metal were opened or created;
> long-term real-world testing is still pending. Feedback is welcome.

---

> **Just want a working version quickly?** In Terminal:
> `curl -fsSL https://raw.githubusercontent.com/JustNotesa/solid-edge-macos/main/install-online.sh | bash`
> — the script opens the Siemens website, waits for the download, and builds everything automatically. This guide explains what happens under the hood.

## Contents

1. [Legal – Please Read First](#1-legal--please-read-first)
2. [What You Get](#2-what-you-get)
3. [Requirements](#3-requirements)
4. [Components](#4-components)
5. [Step by Step](#5-step-by-step)
6. [What the Fixes Do (and Why)](#6-what-the-fixes-do-and-why)
7. [Troubleshooting](#7-troubleshooting)
8. [Known Gaps](#8-known-gaps)
9. [Sources and Credits](#9-sources-and-credits)

---

## 1. Legal – Please Read First

- **Do not distribute the finished DMG publicly.** It contains the installed Solid Edge software and the
  personal Community license file from your download. The Community Edition is free, but only for
  private, non-commercial use and only with your own registration at Siemens. Share the **guide and
  the scripts**, not the DMG. Everyone must download the installer from Siemens themselves.
- Wine (LGPL), DXVK (zlib), Mesa (MIT), nanosvg (zlib), and MoltenVK (Apache 2.0) are free software; the
  custom patches are under the same licenses as the respective patched software.
- Microsoft WebView2 Runtime and Visual C++ Redistributable are installed from the original installers.
- Solid Edge is a trademark of Siemens. This project is not affiliated with Siemens, Microsoft, or Apple.

---

## 2. What You Get

- **“Solid Edge 2026” in the Applications folder**, launchable by double-clicking like any Mac app (no
  “Right-click → Open” needed because the app is built on your Mac).
- The app is **shipped small** (launcher, wait window, icon, uninstaller app). Reason: on the very first
  launch, macOS verifies every byte in the app bundle without showing anything — empty 0.5 s, with Wine 5 s,
  with 13 GB 77 s. Anything added to the bundle after the first launch is not re-verified (even after moving it);
  a copy of the full app on another Mac, however, is (over 4 minutes).
- On first launch, the wait window immediately appears with progress and live output until Solid Edge's own
  splash screen shows up. In it, you choose once how Solid Edge is set up (“Continue”/“Cancel”):

  | | **Installed** (recommended, preselected) | **Portable** |
  |---|---|---|
  | Wine | inside the app (`Contents/Resources/wine`) | inside the app (`Contents/Resources/wine`) |
  | “Windows” folder (prefix, with Solid Edge settings) | `~/Library/Application Support/SolidEdge2026/prefix` | inside the app (`Contents/Resources/inhalt/prefix`) |
  | `start.log`, `status.txt` | `~/Library/Application Support/SolidEdge2026/` | `Contents/Resources/inhalt/` |
  | Updating the app | Settings are preserved; only Wine and graphics DLLs are updated | Resets Solid Edge settings |
  | Uninstalling | “Uninstall Solid Edge” (see below) | Delete the app — nothing remains outside |

  In both cases, Documents/Desktop/Downloads inside the prefix map to the Mac folders, and drive `Z:` is the
  Mac disk. The Windows username is simply `user` (older installations keep their previous name;
  the launcher passes it to Wine via `USER`/`WINEUSERNAME`) — your Mac username does not appear in the
  Windows environment. For Portable, the window states: “Updating the app resets the Solid Edge settings.
  Drawings in your Mac folders are preserved.” and “After copying to another Mac, the first launch takes
  a long time (macOS verifies the full 13 GB).” The chosen mode is stored in
  `Contents/Resources/modus.txt`; `SE_MODUS=installiert|portabel` skips the prompt.
- The app must reside in a **writable folder** (e.g., Applications). Launched directly from the DMG or via
  App Translocation (started from “Downloads” without moving it), it will refuse to start and ask you to
  drag it to the Applications folder first.
- **Uninstalling (Installed):** The launcher places **“Uninstall Solid Edge”** next to the app (usually in
  Applications). It shows what will be removed (with sizes), asks you to quit Solid Edge if running, and moves
  the app, working folder, and itself to the Trash via Finder (or `/usr/bin/trash`) — nothing is permanently
  deleted, and drawings in Documents/Desktop/Downloads are kept. The first time, macOS may ask whether it
  is allowed to control Finder.
- Older installations (Wine and prefix in `~/Library/Application Support/SolidEdge2026`) are treated as Installed:
  on the next update, Wine moves into the app, `…/SolidEdge2026/wine` disappears, prefix and settings
  are preserved, and the uninstaller app is added.
- Performance on the test Mac: launch in ~30 s, ~25 threads, ~1.7 GB memory, smooth orbiting/zooming.
- Optional: `SolidEdge2026-macOS.dmg` (~5.7 GB) for your other **own** Macs, without personal data.

---

## 3. Requirements

| Requirement | Notes |
|---|---|
| Mac with Apple Silicon, macOS 13 or newer | Tested with macOS 26 |
| ~40 GB free disk space during installation | ~15 GB afterward (whether installed or portable); build files are deleted |
| Internet, ~1 GB downloads + 5 GB Siemens installer | Wine, DXVK, Mesa, WebView2, .NET |
| Siemens account (free) | To download the Community Edition |
| ~30 minutes | Most of the time is spent installing .NET |

Everything else — Rosetta 2, [Homebrew](https://brew.sh) with `winetricks` and `p7zip` — is installed automatically
by the command if needed (macOS may ask once for your password).

> **Homebrew Wine does not work:** Homebrew's Wine casks have been blocked since 2026-09-01 due to Gatekeeper.
> Therefore we use a portable Wine from the Gcenx builds (see below), which does not require installation.

---

## 4. Components

```
Solid Edge (Windows, x86_64)
 ├─ UI: Direct2D ────────► d2d1.dll (custom build, Wine 11.21 + SVG + shared device)
 │                           └─► Direct3D 10/11 ──► DXVK 1.10.3 ──► Vulkan ──► MoltenVK ──► Metal (GPU)
 ├─ 3D Viewport: OpenGL ─► opengl32.dll (custom wrapper) ──► Mesa 22.0.3 Zink ──► Vulkan ──► MoltenVK ──► Metal (GPU)
 ├─ Start Page: WebView2 (Microsoft Edge Runtime, Wine's own Direct3D)
 └─ all running in Wine Staging 11.18 (x86_64) under Rosetta 2
```

| Component | Version | Source |
|---|---|---|
| Wine Staging | 11.18 | [Gcenx/macOS_Wine_builds](https://github.com/Gcenx/macOS_Wine_builds/releases) (portable, in `runtime/Wine Staging.app`) |
| DXVK-macOS | 1.10.3 async (2023-05-07) | [Gcenx/DXVK-macOS](https://github.com/Gcenx/DXVK-macOS/releases) → `runtime/dxvk/` |
| Mesa for Windows | **22.0.3** (this exact version!) | [pal1000/mesa-dist-win](https://github.com/pal1000/mesa-dist-win/releases/tag/22.0.3) – downloaded by `install-opengl.sh` |
| Wine sources for d2d1 | 11.21 | [dl.winehq.org](https://dl.winehq.org/wine/source/11.x/) – downloaded by `d2d1-build/build.sh` |
| nanosvg | from solid-edge-wine-fixes | [JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes) `third_party/nanosvg` |
| WebView2 Runtime | Evergreen x64 | [Microsoft](https://go.microsoft.com/fwlink/?linkid=2124701) – downloaded by `install.sh` |
| .NET Framework 4.8 | – | via `winetricks dotnet48` |

**Why specifically Mesa 22.0.3?** Newer Mesa versions output the Zink image via a dedicated Vulkan surface, which
Wine's Mac driver places above all other windows (gray block, menus obscured). Starting with 25.2, Zink also
requires the Vulkan feature `nullDescriptor`, which MoltenVK lacks. 22.0.3 reads back the GPU image and outputs
it via GDI — which matches Solid Edge's own drawing model.

---

## 5. Step by Step

### 5.1 The Fast Path: One Command

Open Terminal (Applications → Utilities → Terminal) and paste:

```bash
curl -fsSL https://raw.githubusercontent.com/JustNotesa/solid-edge-macos/main/install-online.sh | bash
```

1. The script checks your Mac, installs Homebrew and Rosetta 2 if needed, and clones/downloads this project into
   `~/solid-edge-macos`. Then it asks whether Solid Edge should be set up as **Installed** (Enter, recommended)
   or **Portable** (see Section 2).
2. It opens the **Siemens website**: register there and download “Solid Edge Community Edition”
   (`Solid_Edge_Community_2026_….zip`, ~5 GB). **Leave the file in “Downloads”** — Terminal waits until the
   download finishes (size stops changing, no `.crdownload`/`.download` left), then continues automatically.
3. After ~30 minutes, **“Solid Edge 2026” is in Applications**, build files are deleted, and the app launches.

You can run the command again at any time: it updates the scripts and skips already completed steps.
You can delete the Siemens download in “Downloads” afterward.

### 5.2 What Happens in Detail

`install-online.sh` invokes `setup.sh --app --aufraeumen --starten`. With `--app`, `setup.sh` first prompts in
Terminal for the mode (Enter = Installed); `--installiert` or `--portabel` set it without prompting, and if an
installation already exists in the working folder (`prefix/`), Installed is assumed without prompting. Then `setup.sh` does:

1. **Check Mac:** Apple Silicon, Rosetta 2 (otherwise `softwareupdate --install-rosetta`), free disk space.
2. **Tools:** `brew install winetricks p7zip` (only what is missing).
3. **Installer:** Look for or wait for `Solid_Edge_Community*.zip` in the project folder or `~/Downloads` and
   extract it into `installer/`.
4. **Download runtimes:** Wine Staging 11.18 (Gcenx) into `runtime/Wine Staging.app` (quarantine attribute is
   removed), DXVK-macOS 1.10.3 into `runtime/dxvk/`.
5. **The two custom DLLs** (`d2d1.dll`, `opengl32.dll`): download from the
   [GitHub Release](https://github.com/JustNotesa/solid-edge-macos/releases) and verify SHA-256 checksums —
   or build from source with `--selbst-bauen` (`brew install mingw-w64`, then
   `d2d1-build/build.sh` downloads Wine 11.21 sources and applies patches `0001` SVG/nanosvg and `0002`
   shared D3D device; `install-opengl.sh` builds the opengl32 wrapper).
6. **`install.sh`:**
   1. Create prefix (`wineboot`, first time only).
   2. **Remove Wine Mono** and clear .NET 4 entries in both registry views — otherwise the .NET installer
      reports “already installed” and does nothing.
   3. **.NET Framework 4.8** via winetricks; a watchdog terminates hanging NGen processes (`mscorsvw.exe` hangs
      indefinitely at 100% CPU under Wine), then the NGen service is disabled.
   4. **Windows 11** as the Windows version.
   5. **Mac keyboard:** both Cmd = Ctrl (Cmd+C/V/Z like on Mac), right Option = Alt, left Option stays Option
      (for @ € { } on German/European keyboards).
   6. **Prevent menus from floating over other apps:** `WindowsFloatWhenInactive=none`.
   7. **Graphics:** DXVK (d3d10core/d3d11/dxgi) and custom `d2d1.dll` into `system32`, overrides set to `native`.
   8. **WebView2 Runtime** silent install; browser options via **WebView2 policy** (Solid Edge ignores
      the environment variable); Edge update services disabled.
   9. **VC++ 2022**, then **Solid Edge** via `msiexec /qn` with the included Community license. The
      installer folder is temporarily mapped as drive `S:` — Wine's msiexec crashes with long Unix paths.
   10. **OpenGL** (`install-opengl.sh`): download Mesa 22.0.3, patch `libgallium_wgl.dll` with
       `patches/patch-mesa-sampler-name.py`, place wrapper + Mesa next to `Edge.exe`, override for Edge.exe only.
   11. **Solid Edge settings:** no IE start window, no “Ordered/Synchronous” popup, ISO Metric templates.
7. **Build app** (`build-dmg.sh --app`): `app/launcher.sh` as launcher, `app/warten.js` as wait window, and
   `app/deinstallieren.sh` as uninstaller app into the bundle; Wine and prefix via APFS clone as “content” into
   `…/SolidEdge2026/neu`, strip personal data (`app/prefix-anonymisieren.py`), copy app to /Applications. App and
   content share the same build ID (`stand.txt`).
   **Pre-setup:** `setup.sh` launches the app once with
   `open -n -W --env SE_NUR_EINRICHTEN=1 --env SE_MODUS=…` — so macOS verifies it while it is small — and tails
   `start.log` in Terminal. The launcher imports the content: Wine into the app, the prefix into the working
   folder or the app depending on the mode (fresh setup: entire prefix; update on Installed: only Wine and
   graphics DLLs, settings preserved) and creates “Uninstall Solid Edge” next to the app for Installed mode.
8. **Clean up** (`--aufraeumen`): delete installer copy, runtimes, project prefix, and build leftovers — Solid Edge
   then lives only inside the app (and in the working folder for Installed mode). **Launch** (`--starten`).

Without `--aufraeumen` (e.g., `./setup.sh --app` after your own `git clone`), the working prefix remains in the
project folder and Solid Edge can also be launched with `./start.sh`.

### 5.3 Testing

Checklist: Ribbon with icons · Open a part (e.g., `C:\Program Files\Siemens\Solid Edge 2026\Training\block.par`)
· 3D view shaded with edges · View cube at bottom right with labels on hover ·
Selection rectangle when dragging · Right-click context menu · Create sketch and “Close Sketch” · Open profile in
an extrusion (new part) → Profile Error Assistant.

### 5.4 DMG for Your Other Macs

```bash
git clone https://github.com/JustNotesa/solid-edge-macos.git && cd solid-edge-macos && ./setup.sh --dmg
```

- Output: `dist/SolidEdge2026-macOS.dmg` (LZFSE; `DMG_FORMAT=ULMO` for LZMA, smaller, significantly slower).
- Personal data is stripped: username → `user` (also stays that way on the other Mac, see Section 2),
  recently-opened lists, registry entries with paths into your home folder (e.g., custom fonts),
  installation source, WebView2 browser profile, usage statistics, logs, computer name, and domain
  (Wine sets them anew from the target Mac on launch), Gecko profile (`wine_gecko`). Afterward, the script scans
  the entire prefix (text and binary, including UTF-16) for username, full name, computer name, domain, and
  8.3 short name (e.g., `ABCD~…`) — if any match is found, `build-dmg.sh` aborts and lists the files.
- The content (Wine + prefix) is stored inside the DMG in the hidden folder `.solidedge-inhalt` next to the app.
- On the other Mac: open DMG, drag app to /Applications, on first launch **Right-click → Open**
  (unsigned); Rosetta 2 must be installed. **Keep the DMG open during the first launch** and choose the mode
  in the wait window — the launcher copies the content from there (~13 GB, a few minutes, with
  progress bar; Wine always into the app, prefix depending on mode); afterward you can eject it. The app will
  not launch directly from the DMG.
- Before sharing, test once with an empty data folder — otherwise you will not catch first-launch bugs.
  To do this, drag the app from the opened DMG into a writable folder (e.g., `~/se-test`, not over your
  own app in Applications) and launch:
  ```bash
  open -n --env SE_DATA_DIR=/tmp/se-test --env SE_MODUS=installiert "$HOME/se-test/Solid Edge 2026.app"
  ```
- **For your own Macs only** — see Section 1.

---

## 6. What the Fixes Do (and Why)

The pattern across almost all bugs: Wine or Mesa behaves slightly differently from Windows in some small detail, and
Solid Edge **silently disables the feature** instead of showing an error message.

| Symptom | Cause | Fix |
|---|---|---|
| Solid Edge crashes on startup | Wine's Direct3D only supports feature level 9_3 on Mac, Direct2D needs 10_0 | DXVK; fixed release order of a render target in d2d1 (use-after-free) |
| Ribbon icons missing | Wine's d2d1 lacks SVG support | SVG documents via nanosvg (patch from solid-edge-wine-fixes) |
| 2,000+ threads, 48 GB memory, hangs | Codejock creates one Direct2D factory per icon → one D3D device each; DXVK 1.10.3 never releases them due to a reference cycle | d2d1 shares one device per thread (cleanup via FLS callback, never under loader lock → no deadlock) |
| 3D viewport blank | Solid Edge needs OpenGL ≥ 3.2 in *compatibility profile*; macOS only offers 2.1 or Core | Mesa 22.0.3 Zink (Vulkan → Metal); an internal variable is named `sampler`, a reserved type in Metal → shader error → byte patch renames it |
| Gray block over everything (with newer Mesa) | Zink's Vulkan surface sits above all windows in Wine's Mac driver; Solid Edge partly draws via GDI | Mesa 22.0.3 outputs via GDI |
| Image export / thumbnails blank | Mesa cannot draw into bitmaps (`PFD_DRAW_TO_BITMAP`) | Wrapper renders into a hidden window and copies into the bitmap |
| No view cube, no selection rectangle | `view.dvx` reads `CRITICAL_SECTION.LockCount` with Windows semantics (Vista+); Wine counts differently → view considered “unregistered”, HUD stays off | Wrapper removes this exact check on load (two conditional jumps, bytes verified beforehand) |
| View cube text / dimension values missing | Mesa's `wglUseFontOutlines` is a stub; Wine's glu32 tessellation mis-tessellates E/F/W | Custom implementation with custom polygon tessellation (nonzero winding rule) |
| “Close Sketch” does nothing | Wine's `OleSetMenuDescriptor` returns `E_FAIL` on the second unhook, Solid Edge silently aborts | Wrapper turns that exact case into `S_OK` |
| Start page / viewport covered by IE window | Legacy IE start window sits over the 3D viewport | `mshtml`/`ieframe` disabled for Edge.exe |

The fixes in the wrapper can be toggled via environment variables (`MEMDC_GL_HUD_VIEW=fix`,
`MEMDC_GL_OLEMENU=fix`, diagnostics with `MEMDC_GL_DEBUG=1`); **no Solid Edge files are modified** —
all patches happen at runtime in memory and verify the expected bytes beforehand.

Detailed analyses (with addresses and measurements) are in `docs/`.

---

## 7. Troubleshooting

- **Logs:** `~/solid-edge-macos/logs/` (installation); app: `~/Library/Application Support/SolidEdge2026/start.log`
  (Installed) or `Solid Edge 2026.app/Contents/Resources/inhalt/start.log` (Portable; right-click the app →
  “Show Package Contents”). More Wine messages: set `WINEDEBUG=err+all` before launching.
- **Hangs on startup, 0% CPU:** search the log for `wait timed out` — this reveals deadlocks and the locks
  involved.
- **Test runs with diagnostics:** `mesa-test.sh` launches Solid Edge with a test file and optional switches
  (relay trace with `TRACE=1 RELAY_INCLUDE='user32.…'` — **never** on KERNEL32/ntdll, that crashes Edge.exe).
- **Window screenshots without screen sharing:** The MCP server in `mcp/` can control Solid Edge via COM and
  capture an image of the entire window from inside the process (`fenster_bild`). Note: the input tool
  with SendInput moves the real mouse cursor; prefer `"methode":"post"`.
- **3D viewport black/gray:** check that the Mesa files and wrapper are next to `Edge.exe`
  (`opengl32.dll`, `mesaogl32.dll`, `libgallium_wgl.dll`, `libglapi.dll`) and `GALLIUM_DRIVER=zink` is set.
  To compare with CPU rendering: `GALLIUM_DRIVER=llvmpipe`.

---

## 8. Known Gaps

- The WebView2 start page (“Start”/“Learn”) remains blank.
- Double-clicking `.par`/`.asm`/`.dft` in Finder does not yet open them in Solid Edge.
- The app is not signed/notarized (Right-click → Open on first launch).
- Portable: The very first launch of Solid Edge takes ~70 s instead of ~20 s — macOS (`tccd`) checks every
  write access into the app bundle; from the second launch onward ~7 s.
- Only briefly tested: assemblies, sheet metal, drawings, synchronous modeling, simulation, 3D printing.
- Wine/Mesa report missing Vulkan features (`logicOp`, `wideLines`, `depth_clip_enable`); in rare
  cases minor rendering glitches are possible.

---

## 9. Sources and Credits

- [cryinkfly/Solid-Edge-on-Linux](https://codeberg.org/cryinkfly/Solid-Edge-on-Linux) – Original idea
- [JustNotesa/solid-edge-wine-fixes](https://github.com/JustNotesa/solid-edge-wine-fixes) – WebView2 settings, SVG patch for d2d1
- [Gcenx](https://github.com/Gcenx) – Wine and DXVK builds for macOS
- [pal1000/mesa-dist-win](https://github.com/pal1000/mesa-dist-win) – Mesa for Windows
- [WineHQ](https://www.winehq.org), [DXVK](https://github.com/doitsujin/dxvk), [Mesa](https://mesa3d.org),
  [MoltenVK](https://github.com/KhronosGroup/MoltenVK), [nanosvg](https://github.com/memononen/nanosvg)
