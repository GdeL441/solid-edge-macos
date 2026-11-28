# Solid Edge MCP Server

Allows AI assistants such as Claude Code or Claude Desktop to control Solid Edge 2026 running under Wine. The server uses Solid Edge's COM automation interface.

```
Claude ──MCP (stdio)──▶ solidedge_mcp.py ──JSON lines (stdin/stdout)──▶ wine sebridge.exe ──COM──▶ Edge.exe
         macOS, Python 3, stdlib only                     persistent .NET 4.8 process in prefix
```

- **`solidedge_mcp.py`** is the MCP server on the macOS side. It reads the environment from `../env.sh` (WINE, WINEPREFIX, MSYNC …) and starts the bridge on the first tool call. It translates paths in both directions (`/Users/…` ↔ `Z:\Users\…`, prefix ↔ `C:\…`).
- **`bridge/sebridge.cs`** is the bridge on the Wine side. It attaches to the running Solid Edge instance via `Marshal.GetActiveObject("SolidEdge.Application")` and executes commands. The server compiles it automatically using `csc.exe` in the prefix whenever `sebridge.exe` is missing or older than the source.

## Requirements

- Solid Edge is installed (`./install.sh`) and **running** (`./start.sh`, or the `starten` tool).
- For `bild`, the opengl32 wrapper from the main session must be next to Edge.exe (`MESA_WRAPPER=1`, `opengl-wrapper/`). Without it, `View.SaveAsImage` only returns the background.
- Python 3.8+; macOS `/usr/bin/python3` is sufficient.

## Registration

### Claude Code

```bash
claude mcp add solidedge --scope user -- /usr/bin/python3 ~/solidedge/mcp/solidedge_mcp.py
```

Without `--scope user`, the server only applies to the current project. Verify with `claude mcp list`. Inside a session, `/mcp` lists the server; the tools are then named `mcp__solidedge__status`, etc.

### Claude Desktop

Add to `~/Library/Application Support/Claude/claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "solidedge": {
      "command": "/usr/bin/python3",
      "args": ["~/solidedge/mcp/solidedge_mcp.py"]
    }
  }
}
```

If the project is located elsewhere, adjust both paths. You can also explicitly set the project directory via the `SE_ROOT` environment variable.

## Tools

| Tool | Purpose |
|---|---|
| `status` | Version, environment, open documents (path, type, modified, mode), active document |
| `starten` | Launch Solid Edge via `start.sh` and wait until COM responds (optionally with a file) |
| `oeffnen` / `neu` / `speichern` / `schliessen` / `aktivieren` | Manage documents (part, sheet metal, assembly, draft/drawing) |
| `exportieren` | Export a copy; format by extension: `.stp`, `.x_t`, `.igs`, `.stl`, `.jt`, drawing `.pdf`/`.dxf` |
| `befehl` | `Application.StartCommand` by ID or constant name (e.g., `PartViewISOView`) |
| `ansicht` | `iso`, `vorne`, `hinten`, `oben`, `unten`, `links`, `rechts`, `dimetrisch`, `trimetrisch`, `einpassen`, `drehen` (axis/degrees), `zoom` |
| `kamera` | Read/set camera (mm) plus model bounding box |
| `bild` | Image of the 3D view (`View.SaveAsImage`, shaded with edges), optionally switching to a standard view first; returned directly as an image to the assistant, or also saved as `.png`/`.jpg`/`.bmp` with `pfad` |
| `fenster_bild` | Screenshot of the entire Solid Edge window as the user sees it: ribbon, PathFinder, 3D viewport, command dialogs, popups, and highlights. Captured inside Edge.exe itself, see “Window Capture” |
| `eingabe` | Mouse and keyboard like a user: move, click, right-click, double-click, drag, keys like `esc` or `strg+z`, text. Coordinates are pixels in the window image. With `danach_bild`, a window image is returned right away, see “Input” |
| `feature_baum` | Features of a part with type and status, or components of an assembly |
| `variablen` / `variable_setzen` | Read and modify the variable table including dimensions (value in mm, SI, or as a formula) |
| `extrusion` | Extrude a sketch on plane `xy`/`xz`/`yz` with rectangle, circle, or polygon (mm) as a protrusion or cutout (finite, symmetric, through all); inner contours become holes |
| `konstanten_suchen` | Search constants from `constant.tlb` (command IDs, enum values) |
| `com_zugriff` | Expert tool for any arbitrary API path, e.g., `ActiveDocument.Models.Item(1).Body.Volume` |

Lengths are given in mm, angles in degrees. Where SI values are returned (`variablen.wert`, `com_zugriff`), this is noted. On the `xz` plane, the sketch y-axis corresponds to the model Z-axis.

## Quick Test Without an MCP Client

```bash
python3 mcp/solidedge_mcp.py --test status
```

```bash
python3 mcp/solidedge_mcp.py --test neu '{"typ":"teil"}'
```

```bash
python3 mcp/solidedge_mcp.py --test extrusion '{"elemente":[{"typ":"rechteck","breite":80,"hoehe":50,"zentriert":true},{"typ":"kreis","durchmesser":12}],"tiefe_mm":20}'
```

The bridge itself can also be invoked directly, one JSON line per command:
`printf '%s\n' '{"id":1,"cmd":"status"}' | wine 'Z:\…\mcp\bridge\sebridge.exe'`.
Bridge stderr goes to `bridge/sebridge.log`.

## Verified (2026-11-01, Solid Edge 226.00.01.04, Wine Staging 11.18, Zink)

Tested against the running Solid Edge instance with `Training\block.par`, both manually as MCP protocol and with `claude -p --mcp-config`:

- **`status`:** version, document list, active document.
- **`oeffnen`:** opens block.par.
- **`befehl`:** `PartViewTopView` (32813) changes the camera to top view.
- **`ansicht`:** `einpassen`, `iso`, `oben`, `drehen` 30° around z.
- **`extrusion`** in a new part, all volumes mathematically verified:
  - Block 80×50×20 mm
  - Hole Ø12 “through all”
  - Symmetric slot on `xz`; result 76,488 mm³ as calculated
  - Rectangle with hole in one profile: 22,233 mm³
  - Symmetric polygon: 4,500 mm³
- **`variable_setzen`:** depth to 12 mm, volume updates accordingly.
- **`exportieren`:** STEP, STL, and `speichern` as .par.
- **`feature_baum`, `variablen`, `kamera`, `konstanten_suchen`, `com_zugriff`.**
- **`bild`** (with opengl32 wrapper): ISO and top views of block.par are accurate. Via `claude -p`, the client extruded a new part, fetched the image, and correctly described it as a block with a through-hole.
- **`fenster_bild`:** DLL loaded into running Edge.exe without crash; one capture takes about 3 s. The image (1520×901) shows title bar, ribbon, prompt bar, PathFinder, the 3D viewport with block.par, and status bar. With an active extrusion command, the command bar and highlighted icon are also visible. Only the view cube is missing, see below.

Not tested: **`starten`**, because Solid Edge was already running and only one session may start and stop it. Assemblies and drawings are also untested, only supported via `status`, `feature_baum`, and `exportieren`.

## Window Capture (`fenster_bild`)

Under Wine, an external process gets only blank images from `PrintWindow`, `GetWindowDC`+`BitBlt`, or `CopyFromScreen`, because the window surface is per-process. macOS screen recording is not enabled. Therefore the capture code runs inside Edge.exe:

- **`capture/secapture.c`** compiles to `secapture-v2.dll`. In any other process the DLL does nothing. In Edge.exe it starts a thread that checks `C:\secapture\anforderung-v2` every 100 ms. The format is documented at the top of `secapture.c`: line 1 `bild` or `eingabe`, line 2 mode or method, line 3 output file, followed by the actions.
  - The protocol version is embedded in both the DLL and filenames because a loaded DLL cannot be replaced. A new version is loaded alongside the old one and uses its own request file. When changing the protocol, increment `PROTOKOLL` in `secapture.c`, `DLL` in `build.sh`/`install.sh`, the default names in `secapture-inject.c`, and `CAPTURE_PROTOKOLL` in the server together.
  - The thread deletes the request file as an acknowledgment.
  - It copies the main window (title starts with “Solid Edge”) via `GetWindowDC`+`BitBlt` (`SRCCOPY|CAPTUREBLT`) into a 32-bit DIB section.
  - It composites all other visible top-level windows of the process on top in Z-order: floating PathFinder, dialogs, menus, tooltips.
  - It writes the result as BMP; on error `<target>.err` is created.
- **`capture/secapture-inject.c`** compiles to `secapture-inject.exe` and loads the DLL into every running Edge.exe via `CreateRemoteThread`+`LoadLibraryW`. Loading multiple times is harmless.
- **Loading the DLL.** Wine Staging 11.18 **does not evaluate `AppInit_DLLs`**: kernel32 only has a stub `LoadAppInitDlls`, and user32 never reads the registry value. Injection avoids needing a restart: the server invokes the injector itself if a request is not acknowledged within 1 s, i.e., once per Solid Edge session.
- **`capture/build.sh`** builds both using mingw-w64. **`capture/install.sh`** copies both to `C:\secapture` in the prefix; with `--inject` it also loads the DLL immediately. The MCP tool copies them automatically if needed.
- **On the MCP side**, `sips` converts the BMP to PNG, optionally downscaling to `max_breite` (default 1600 px).

Limitations:
- **`print` mode (WM_PRINT)** does not include the 3D viewport. Therefore `bitblt` is the default.
- **View cube.** On 11-01 it was missing in the capture. On 11-02, after restarting with a modified wrapper, it was visible at the bottom right in sketch mode. It is not a separate window: underneath the viewport there is only the GL child window “Jupiter 3D View”, so the cube is drawn into the OpenGL content. The 3D viewport itself appears because the opengl32 wrapper copies the GL image back into the GDI window surface. Anything that only goes to screen output (Vulkan/Metal layer, possibly overlays) is missing from the GDI image. Two ways to add it:
  - Have the wrapper also copy overlays into the surface.
  - Have the DLL hook `SwapBuffers`/`wglSwapLayerBuffers` in Edge.exe and read the finished 3D viewport image via `glReadPixels`, then composite it at the position of “Jupiter 3D View”.
- **Off-screen parts.** If the window is partially off-screen (e.g., at x = −4), black borders appear there.

## Input (`eingabe`)

Input is executed by the same thread inside Edge.exe. Coordinates are pixels relative to the top-left corner of the main window, as in the window capture. If the image was scaled down (`skalierung` < 1), `bildkoordinaten: true` scales them back.

- **`methode: sendinput`** (default) goes through Wine as real input: hover, mouse capture, `WM_CONTEXTMENU`, and focus behave just like a real user. Warning: this **moves the real Mac mouse cursor**. If someone is using the mouse at the same time, inputs will collide.
- **`methode: post`** is the fallback. Mouse events are sent as `WM_*BUTTON*`/`WM_MOUSEMOVE` to the deepest visible window under the point (`WindowFromPoint` and `ChildWindowFromPointEx`). Right-click also sends `WM_CONTEXTMENU`. Keys are sent as `WM_KEY*` or `WM_CHAR` to the GUI thread's focus window (`GetGUIThreadInfo`). The Mac cursor remains untouched. **This path is still untested.**
- **Tested (2026-11-02):** only a single right-click via SendInput into the 3D area. According to the log, the input landed in the “Jupiter 3D View” window; no context menu was seen. However, the user was working in a sketch at the same time, so the result is inconclusive. Keys, dragging, and `methode: post` are still open.
- **Before any input, make sure nobody is currently working in Solid Edge:** otherwise inputs interfere with each other, and SendInput takes the mouse cursor away from the user.
- **Feedback.** The tool returns a log: method, screen point, window (class) under the point, errors.

Command-line examples:

```bash
python3 mcp/solidedge_mcp.py --test eingabe '{"aktionen":[{"aktion":"rechtsklick","x":1250,"y":500}]}'
```

```bash
python3 mcp/solidedge_mcp.py --test eingabe '{"aktionen":[{"aktion":"taste","tasten":"esc"}]}'
```

```bash
python3 mcp/solidedge_mcp.py --test eingabe '{"aktionen":[{"aktion":"ziehen","x":600,"y":400,"x2":800,"y2":500}],"methode":"post"}'
```

```bash
python3 mcp/solidedge_mcp.py --test fenster_bild '{"pfad":"/tmp/se.png","zurueckgeben":false}'
```

With `--test`, only the dimensions of images are printed. To inspect them, call `fenster_bild` with `pfad`.

## Wine Pitfalls Worked Around by the Bridge

- **Profile arrays.** Many feature methods expect `SAFEARRAY(IDispatch)*`. However, the C# `dynamic` binder sends `SAFEARRAY(VARIANT)`, resulting in `DISP_E_TYPEMISMATCH`. Passing byref with the right type crashes Wine's IDispatch proxy. Therefore `DispAufruf()` invokes `IDispatch::Invoke` raw and passes the array **by value** as `VT_ARRAY|VT_DISPATCH`. Wine's `ITypeInfo::Invoke` in the Solid Edge process correctly turns this into a pointer.
- **First body.** `Models.AddFiniteExtrudedProtrusion` always returns `E_FAIL` under Wine. The verbose variant `Models.AddExtrudedProtrusion` with all 35 parameters works. Subsequent protrusions and cutouts use `ExtrudedProtrusions/ExtrudedCutouts.AddFinite/AddThroughAll`, which do not need an array.
- **Rotation.** `View.RotateCamera` expects degrees, not radians, as confirmed by measurement.
- **Images.** `View.SaveAsImage` renders into a bitmap. With Mesa alone it stays blank except for the background. Only the main session's opengl32 wrapper turns it into real images.
- **Hanging calls.** If no response arrives (e.g., due to an open dialog in Solid Edge), the server discards the bridge after the timeout and restarts it on the next call.
- **Type libraries.** The API signatures come from the installation's type libraries, dumped with `tools/tlbdump.exe` (`tools/tlbdump.cs`), e.g.:
  `wine tools/tlbdump.exe "C:\Program Files\Siemens\Solid Edge 2026\Program\Part.tlb" > Part.txt`
