# Solid Edge MCP Server

Allows AI assistants such as Claude Code or Claude Desktop to control Solid Edge 2026 running under MetalSharp Wine 17.0 via Solid Edge's COM automation interface.

```
MCP Client ──MCP (stdio)──▶ solidedge_mcp.py ──JSON lines (stdin/stdout)──▶ wine sebridge.exe ──COM──▶ Edge.exe
              macOS, Python 3, stdlib only                   persistent .NET 4.8 process in prefix
```

- **`solidedge_mcp.py`** is the MCP server on the macOS side. It reads the environment from `../env.sh` (`WINE`, `WINEPREFIX`, `WINEMSYNC=1`, Mullion, WineMetalGL) and starts the bridge on the first tool call. It translates paths in both directions (`/Users/...` ↔ `Z:\Users\...`, prefix ↔ `C:\...`).
- **`bridge/sebridge.cs`** is the bridge on the Wine side. It attaches to the running Solid Edge instance via `Marshal.GetActiveObject("SolidEdge.Application")` and executes commands. The server compiles it automatically with `csc.exe` in the prefix whenever `sebridge.exe` is missing or older than `sebridge.cs`.

## Requirements

- Solid Edge 2026 installed (`./setup.sh` or `./install.sh`) and **running** (`./start.sh`, or the `start` tool).
- Python 3.8+; macOS `/usr/bin/python3` is sufficient.
- For `image`, `opengl-wrapper` (`opengl32.dll` + `wmgl_opengl32.dll`) must be deployed next to `Edge.exe` (handled automatically by `./apply-config.sh`).

## Registration

### Claude Code

```bash
claude mcp add solidedge --scope user -- /usr/bin/python3 /path/to/solid-edge-macos/mcp/solidedge_mcp.py
```

### Claude Desktop

Add to `~/Library/Application Support/Claude/claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "solidedge": {
      "command": "/usr/bin/python3",
      "args": ["/path/to/solid-edge-macos/mcp/solidedge_mcp.py"]
    }
  }
}
```

You can also override the project directory with the `SE_ROOT` environment variable.

## Tools

| Tool | Purpose |
|---|---|
| `status` | Version, environment, open documents (path, type, modified, modeling mode), active document |
| `start` | Launch Solid Edge via `start.sh` and wait until COM responds (optionally with a file) |
| `open` / `new` / `save` / `close` / `activate` | Manage documents (`part`, `sheetmetal`, `assembly`, `draft`) |
| `export` | Export a copy; format by extension: `.stp`, `.x_t`, `.igs`, `.stl`, `.jt`, drawing `.pdf`/`.dxf` |
| `command` | `Application.StartCommand` by ID or constant name (e.g., `PartViewISOView`) |
| `view` | `fit`, `iso`, `front`, `back`, `top`, `bottom`, `left`, `right`, `dimetric`, `trimetric`, `rotate` (axis/angle), `zoom` |
| `camera` | Read/set camera (mm) plus model bounding box |
| `image` | Render the 3D view (`View.SaveAsImage`), optionally saving to `.png`/`.jpg`/`.bmp` |
| `window_image` | Capture the entire Solid Edge window from inside `Edge.exe` (`bitblt` or `print`) |
| `input` | Mouse and keyboard input inside `Edge.exe` (`move`, `click`, `rightclick`, `dblclick`, `down`, `up`, `drag`, `key`, `text`, `wait`) |
| `feature_tree` | Features of a part with type and status, or components of an assembly |
| `variables` / `set_variable` | Read and modify variables and dimensions (`value_mm`, SI `value`, or `formula`) |
| `extrude` | Extrude closed contours (`rectangle`, `circle`, `polygon`) on `xy`/`xz`/`yz` as `protrusion` or `cutout` |
| `search_constants` | Search constants from `constant.tlb` (command IDs, enum values) |
| `com_access` | Expert tool for arbitrary API paths starting from `SolidEdge.Application` |
| `bench` | In-process 3D viewport orbit benchmark (`View.Update()` median/mean/p95/max ms) |

Lengths are given in mm and angles in degrees (except raw SI values explicitly labeled as such).

## Quick Test Without an MCP Client

```bash
python3 mcp/solidedge_mcp.py --test status
python3 mcp/solidedge_mcp.py --test new '{"type":"part"}'
python3 mcp/solidedge_mcp.py --test extrude '{"elements":[{"type":"rectangle","width":80,"height":50,"centered":true},{"type":"circle","diameter":12}],"depth_mm":20}'
```

Bridge stderr logs to `mcp/bridge/sebridge.log`.

## Window Capture & Input (`capture/`)

Under Wine, an external process gets blank images from `PrintWindow`/`BitBlt` because window surfaces are per-process. `mcp/capture/secapture.c` builds `secapture-v2.dll` and `mcp/capture/secapture-inject.c` builds `secapture-inject.exe`, which loads the DLL into `Edge.exe` via `CreateRemoteThread` + `LoadLibraryW` and polls `C:\secapture\request-v2`.

Build with:

```bash
./mcp/capture/build.sh
```
