#!/usr/bin/env python3
"""MCP server for Solid Edge 2026 under Wine (macOS).

Speaks MCP over stdio (JSON-RPC, one message per line) and forwards calls to
bridge/sebridge.exe. The bridge runs persistently in Wine, attaches to the
running Solid Edge instance via COM, and answers one JSON request per line.

Standard library only; runs on Python 3.8+ (including macOS /usr/bin/python3).
"""
import base64
import json
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SE_ROOT = os.environ.get("SE_ROOT") or os.path.dirname(HERE)
BRIDGE_CS = os.path.join(HERE, "bridge", "sebridge.cs")
BRIDGE_EXE = os.path.join(HERE, "bridge", "sebridge.exe")
LOG = os.path.join(HERE, "bridge", "sebridge.log")
CSC = r"C:\windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
VERSION = "0.2.0"


def log(*parts):
    print("[solidedge-mcp]", *parts, file=sys.stderr, flush=True)


# ---------------------------------------------------------------- Environment / Paths

_env = None


def wine_env():
    """Load environment from env.sh (WINE, WINEPREFIX, WINEMSYNC ...) - must match the running wineserver."""
    global _env
    if _env is None:
        script = 'source "$1/env.sh" >/dev/null 2>&1; env -0'
        raw = subprocess.run(["bash", "-c", script, "bash", SE_ROOT], capture_output=True, check=True).stdout
        _env = dict(line.split("=", 1) for line in raw.decode("utf-8", "replace").split("\0") if "=" in line)
        _env["WINEDEBUG"] = "-all"
    return _env


def prefix():
    return wine_env().get("WINEPREFIX", os.path.join(SE_ROOT, "prefix"))


def win_path(p):
    """macOS path -> Windows path (C:\\... in prefix, otherwise Z:\\...). Windows paths remain unchanged."""
    if not p:
        return p
    if re.match(r"^[A-Za-z]:[\\/]", p) or "\\" in p:
        return p
    p = os.path.abspath(os.path.expanduser(p))
    drive_c = os.path.realpath(os.path.join(prefix(), "drive_c"))
    real = os.path.realpath(p) if os.path.exists(p) else p
    if real == drive_c or real.startswith(drive_c + os.sep):
        return "C:" + real[len(drive_c):].replace("/", "\\") or "C:\\"
    return "Z:" + p.replace("/", "\\")


def mac_path(p):
    """Windows path -> macOS path (for return values)."""
    if not isinstance(p, str):
        return p
    m = re.match(r"^([A-Za-z]):\\(.*)$", p)
    if not m:
        return p
    drive, rest = m.group(1).lower(), m.group(2).replace("\\", "/")
    if drive == "z":
        return "/" + rest
    if drive == "c":
        return os.path.join(prefix(), "drive_c", rest)
    return p


def add_mac_paths(obj):
    """Adds a 'path_mac' field next to every 'path' field containing a Windows path."""
    if isinstance(obj, dict):
        out = {}
        for k, v in obj.items():
            out[k] = add_mac_paths(v)
            if k == "path" and isinstance(v, str) and re.match(r"^[A-Za-z]:\\", v):
                out["path_mac"] = mac_path(v)
        return out
    if isinstance(obj, list):
        return [add_mac_paths(x) for x in obj]
    return obj


def solid_edge_running():
    return subprocess.run(["pgrep", "-qf", r"Program[/\\]Edge\.exe"]).returncode == 0


# ---------------------------------------------------------------- Bridge

class BridgeError(Exception):
    pass


class Bridge:
    def __init__(self):
        self.proc = None
        self.responses = queue.Queue()
        self.next_id = 0
        self.lock = threading.Lock()

    def compile(self):
        if os.path.exists(BRIDGE_EXE) and os.path.getmtime(BRIDGE_EXE) >= os.path.getmtime(BRIDGE_CS):
            return
        log("compiling bridge ...")
        env = wine_env()
        cmd = [env["WINE"], CSC, "/nologo", "/r:System.Web.Extensions.dll", "/r:Microsoft.CSharp.dll",
               "/out:" + win_path(BRIDGE_EXE), win_path(BRIDGE_CS)]
        r = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=300)
        output = r.stdout.decode("utf-8", "replace")
        errors = [line for line in output.splitlines() if "error" in line]
        if errors or not os.path.exists(BRIDGE_EXE):
            raise BridgeError("Failed to compile bridge:\n" + output)

    def _reader(self, proc):
        for line in proc.stdout:
            line = line.decode("utf-8", "replace").strip()
            if not line.startswith("{"):
                continue
            try:
                self.responses.put(json.loads(line))
            except ValueError:
                log("unreadable line:", line[:200])
        self.responses.put(None)

    def running(self):
        return self.proc is not None and self.proc.poll() is None

    def start(self):
        if self.running():
            return
        if not solid_edge_running():
            raise BridgeError("Solid Edge is not running. Launch it first with the \"start\" tool (or ./start.sh).")
        self.compile()
        env = wine_env()
        self.responses = queue.Queue()
        with open(LOG, "ab") as logfile:
            self.proc = subprocess.Popen([env["WINE"], win_path(BRIDGE_EXE)], env=env, cwd=SE_ROOT,
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=logfile,
                                         start_new_session=True)
        threading.Thread(target=self._reader, args=(self.proc,), daemon=True).start()
        try:
            first = self.responses.get(timeout=60)
        except queue.Empty:
            first = None
        if not first or not first.get("ready"):
            self.stop()
            raise BridgeError("Bridge failed to start (see %s)." % LOG)

    def stop(self):
        if self.proc is None:
            return
        try:
            if self.proc.poll() is None:
                try:
                    self.proc.stdin.write(b'{"cmd":"quit"}\n')
                    self.proc.stdin.flush()
                    self.proc.wait(timeout=5)
                except Exception:
                    pass
            if self.proc.poll() is None:
                self.proc.kill()
        finally:
            self.proc = None

    def call(self, cmd, args=None, timeout=120):
        with self.lock:
            for _ in range(2):
                self.start()
                self.next_id += 1
                rid = self.next_id
                try:
                    self.proc.stdin.write((json.dumps({"id": rid, "cmd": cmd, "args": args or {}}) + "\n").encode())
                    self.proc.stdin.flush()
                except (BrokenPipeError, OSError):
                    self.stop()
                    continue
                deadline = time.time() + timeout
                while True:
                    try:
                        reply = self.responses.get(timeout=max(0.1, deadline - time.time()))
                    except queue.Empty:
                        self.stop()
                        raise BridgeError("No response from Solid Edge after %d s (open dialog?)." % timeout)
                    if reply is None:
                        self.stop()
                        break
                    if reply.get("id") == rid:
                        if reply.get("ok"):
                            return reply.get("result")
                        raise BridgeError(reply.get("error") or "unknown error")
            raise BridgeError("Bridge exited unexpectedly (see %s)." % LOG)


    def batch(self, calls, stop_on_error=True, timeout=180):
        return self.call("batch", {"calls": list(calls), "stop_on_error": bool(stop_on_error)}, timeout=timeout)


bridge = Bridge()


# ---------------------------------------------------------------- Tools

def _vec3():
    return {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}


ELEMENT_SCHEMA = {
    "type": "object",
    "properties": {
        "type": {"type": "string", "enum": ["rectangle", "circle", "polygon"]},
        "x": {"type": "number", "description": "rectangle: bottom-left corner (or center if centered=true), circle: center; mm"},
        "y": {"type": "number", "description": "same as x; mm"},
        "width": {"type": "number", "description": "rectangle: width in mm"},
        "height": {"type": "number", "description": "rectangle: height in mm"},
        "centered": {"type": "boolean", "description": "rectangle: x/y is the center"},
        "radius": {"type": "number", "description": "circle: radius in mm"},
        "diameter": {"type": "number", "description": "circle: diameter in mm (instead of radius)"},
        "points": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                   "description": "polygon: vertices [[x,y],...] in mm, automatically closed"},
    },
    "required": ["type"],
}


def t_status(a):
    return bridge.call("status")


def t_open(a):
    return bridge.call("open", {"path": win_path(a["path"])}, timeout=300)


def t_new(a):
    args = {"type": a.get("type", "part")}
    if a.get("template"):
        args["template"] = win_path(a["template"])
    if a.get("mode"):
        args["mode"] = a["mode"]
    return bridge.call("new", args, timeout=180)


def t_save(a):
    args = {"path": win_path(a["path"])} if a.get("path") else {}
    return bridge.call("save", args, timeout=300)


def t_export(a):
    path = os.path.abspath(os.path.expanduser(a["path"])) if not re.match(r"^[A-Za-z]:", a["path"]) else a["path"]
    if path.startswith("/"):
        os.makedirs(os.path.dirname(path), exist_ok=True)
    return bridge.call("export", {"path": win_path(path)}, timeout=600)


def t_close(a):
    return bridge.call("close", {"save": bool(a.get("save", False))}, timeout=120)


def t_activate(a):
    return bridge.call("activate", {"name": a["name"]})


def t_command(a):
    if "id" not in a and "name" not in a:
        raise BridgeError("specify id or name")
    return bridge.call("command", {"name": str(a.get("name") or a.get("id"))})


def t_view(a):
    return bridge.call("view", a)


def t_bench(a):
    return bridge.call("bench", a, timeout=300)


def t_camera(a):
    return bridge.call("camera", a)


def t_tree(a):
    return bridge.call("tree")


def t_variables(a):
    return bridge.call("variables", {"filter": a.get("filter", "*")})


def t_set_variable(a):
    return bridge.call("set_variable", a, timeout=180)


def t_extrude(a):
    return bridge.call("extrude", a, timeout=300)


def t_constants(a):
    return bridge.call("constants", a)


def t_com(a):
    return bridge.call("com", a, timeout=300)


IMAGE_TYPES = {".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".bmp": "image/bmp"}


def t_image(a):
    """Saves the current 3D view as an image (View.SaveAsImage) and returns it to the client."""
    dest = a.get("path")
    if dest:
        dest = os.path.abspath(os.path.expanduser(dest))
        os.makedirs(os.path.dirname(dest), exist_ok=True)
    else:
        folder = os.path.join(tempfile.gettempdir(), "solidedge-mcp")
        os.makedirs(folder, exist_ok=True)
        dest = os.path.join(folder, "view-%d.png" % int(time.time() * 1000))
    ext = os.path.splitext(dest)[1].lower()
    if ext not in IMAGE_TYPES:
        raise BridgeError("Choose image format via extension: .png, .jpg, or .bmp")
    width, height = int(a.get("width", 1024)), int(a.get("height", 768))
    if a.get("view"):
        results = bridge.batch([
            {"cmd": "view", "args": {"kind": a["view"]}},
            {"cmd": "image", "args": {"path": win_path(dest), "width": width, "height": height}},
        ], stop_on_error=True, timeout=180)
        if not results or not results[0].get("ok"):
            raise BridgeError((results[0].get("error") if results else None) or "view failed")
        if len(results) < 2 or not results[1].get("ok"):
            raise BridgeError((results[1].get("error") if len(results) > 1 else None) or "image failed")
        info = results[1].get("result")
    else:
        info = bridge.call("image", {"path": win_path(dest), "width": width, "height": height}, timeout=180)
    if not os.path.exists(dest) or os.path.getsize(dest) == 0:
        raise BridgeError("Solid Edge did not write an image (%s)." % json.dumps(info, ensure_ascii=False))
    result = {"path_mac": dest, "width": width, "height": height, "bytes": os.path.getsize(dest)}
    if a.get("return_image", True):
        with open(dest, "rb") as f:
            result["_images"] = [{"type": "image", "mimeType": IMAGE_TYPES[ext],
                                  "data": base64.b64encode(f.read()).decode("ascii")}]
        if not a.get("path"):
            os.remove(dest)
            result["path_mac"] = None
    return result


CAPTURE_SRC = os.path.join(HERE, "capture")
CAPTURE_PROTOCOL = 2
CAPTURE_DLL = "secapture-v%d.dll" % CAPTURE_PROTOCOL
last_scale = 1.0


def install_capture():
    """Copy DLL + injector to C:\\secapture in the prefix (like capture/install.sh)."""
    dest = os.path.join(prefix(), "drive_c", "secapture")
    os.makedirs(dest, exist_ok=True)
    for name in (CAPTURE_DLL, "secapture-inject.exe"):
        src, dst = os.path.join(CAPTURE_SRC, name), os.path.join(dest, name)
        if not os.path.exists(src):
            raise BridgeError("%s is missing - run mcp/capture/build.sh first." % src)
        if not os.path.exists(dst) or os.path.getmtime(dst) < os.path.getmtime(src):
            try:
                with open(src, "rb") as fq, open(dst, "wb") as fz:
                    fz.write(fq.read())
            except OSError:
                pass
    return dest


def _wait(cond, seconds):
    deadline = time.time() + seconds
    delay = 0.005
    while time.time() < deadline:
        if cond():
            return True
        rem = deadline - time.time()
        if rem <= 0:
            break
        time.sleep(min(delay, rem))
        delay = min(0.05, delay * 2)
    return cond()


def capture_request(lines, result_path, timeout=30):
    if not solid_edge_running():
        raise BridgeError("Solid Edge is not running.")
    folder = install_capture()
    req_file = os.path.join(folder, "request-v%d" % CAPTURE_PROTOCOL)
    win_result = "C:\\secapture\\" + os.path.basename(result_path)
    content = "\n".join([lines[0], lines[1], win_result] + list(lines[2:])) + "\n"
    with open(req_file + ".tmp", "w", encoding="utf-8") as f:
        f.write(content)
    os.replace(req_file + ".tmp", req_file)
    if not _wait(lambda: not os.path.exists(req_file), 1.0):
        env = wine_env()
        r = subprocess.run([env["WINE"], "C:\\secapture\\secapture-inject.exe", "C:\\secapture\\" + CAPTURE_DLL],
                           env=env, cwd=SE_ROOT, stdin=subprocess.DEVNULL, capture_output=True, timeout=120)
        if not _wait(lambda: not os.path.exists(req_file), 5):
            try:
                os.remove(req_file)
            except OSError:
                pass
            raise BridgeError("DLL in Edge.exe is not responding. Injector: %s" %
                              r.stdout.decode("utf-8", "replace").strip())
    if not _wait(lambda: os.path.exists(result_path) or os.path.exists(result_path + ".err"), timeout):
        raise BridgeError("No response from Edge.exe after %d s." % timeout)
    if os.path.exists(result_path + ".err"):
        with open(result_path + ".err", encoding="utf-8", errors="replace") as f:
            msg = f.read()
        os.remove(result_path + ".err")
        raise BridgeError("Error in Edge.exe: " + msg)


def t_window_image(a):
    global last_scale
    stamp = int(time.time() * 1000)
    bmp = os.path.join(prefix(), "drive_c", "secapture", "window-%d.bmp" % stamp)
    mode = "print" if a.get("mode") == "print" else "bitblt"
    capture_request(["image", mode], bmp)

    max_width = int(a.get("max_width", 1600))
    dest = os.path.abspath(os.path.expanduser(a["path"])) if a.get("path") else os.path.join(
        tempfile.gettempdir(), "solidedge-mcp", "window-%d.png" % stamp)
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    ext = os.path.splitext(dest)[1].lower()
    fmt = {".png": "png", ".jpg": "jpeg", ".jpeg": "jpeg", ".bmp": "bmp"}.get(ext)
    if not fmt:
        os.remove(bmp)
        raise BridgeError("Choose image format via extension: .png, .jpg, or .bmp")
    width = height = None
    try:
        info = subprocess.run(["sips", "-g", "pixelWidth", "-g", "pixelHeight", bmp], capture_output=True, text=True).stdout
        width = int(re.search(r"pixelWidth: (\d+)", info).group(1))
        height = int(re.search(r"pixelHeight: (\d+)", info).group(1))
        cmd = ["sips", "-s", "format", fmt]
        if width > max_width:
            cmd += ["--resampleWidth", str(max_width)]
        subprocess.run(cmd + [bmp, "--out", dest], capture_output=True, check=True)
    finally:
        os.remove(bmp)
    last_scale = min(1.0, float(max_width) / width) if width else 1.0
    result = {"path_mac": dest, "window_px": [width, height], "scale": round(last_scale, 4),
              "mode": mode, "bytes": os.path.getsize(dest)}
    if a.get("return_image", True):
        with open(dest, "rb") as f:
            result["_images"] = [{"type": "image", "mimeType": IMAGE_TYPES[ext],
                                  "data": base64.b64encode(f.read()).decode("ascii")}]
        if not a.get("path"):
            os.remove(dest)
            result["path_mac"] = None
    return result


def _action_line(act, factor):
    kind = str(act.get("action", "")).lower()
    btn = str(act.get("button", "") or "")

    def xy(kx="x", ky="y"):
        if kx not in act or ky not in act:
            raise BridgeError("Action %s requires %s and %s" % (kind, kx, ky))
        return "%d %d" % (round(float(act[kx]) / factor), round(float(act[ky]) / factor))

    if kind == "move":
        return "move " + xy()
    if kind == "click":
        return ("click %s %s" % (xy(), btn)).strip()
    if kind == "rightclick":
        return "click %s right" % xy()
    if kind == "dblclick":
        return ("dblclick %s %s" % (xy(), btn)).strip()
    if kind == "down":
        return ("down %s %s" % (xy(), btn)).strip()
    if kind == "up":
        return ("up %s %s" % (xy(), btn)).strip()
    if kind == "drag":
        return ("drag %s %s %s" % (xy(), xy("x2", "y2"), btn)).strip()
    if kind in ("key", "keys"):
        combo = str(act.get("keys") or act.get("key") or "").replace(" ", "")
        if not combo:
            raise BridgeError("Action key requires \"keys\", e.g. esc or ctrl+z")
        return "key " + combo.lower()
    if kind == "text":
        return "text " + str(act.get("text", "")).replace("\n", " ")
    if kind == "wait":
        return "wait %d" % int(act.get("ms", 200))
    raise BridgeError("Unknown action: %s" % kind)


def t_input(a):
    actions = a.get("actions") or []
    if isinstance(actions, dict):
        actions = [actions]
    if not actions:
        raise BridgeError("actions is missing")
    factor = last_scale if a.get("image_coords") else 1.0
    lines = [_action_line(x, factor) for x in actions]
    method = "post" if a.get("method") == "post" else "sendinput"
    result_file = os.path.join(prefix(), "drive_c", "secapture", "input-%d.txt" % int(time.time() * 1000))
    duration = sum(int(x.get("ms", 0)) for x in actions if str(x.get("action")).lower() == "wait") / 1000.0
    capture_request(["input", method] + lines, result_file, timeout=30 + int(duration))
    with open(result_file, encoding="utf-8", errors="replace") as f:
        trace = f.read().strip()
    os.remove(result_file)
    reply = {"method": method, "log": trace.splitlines()}
    if a.get("capture_after", False):
        time.sleep(int(a.get("wait_ms", 500)) / 1000.0)
        img = t_window_image({"max_width": a.get("max_width", 1600)})
        reply["_images"] = img.pop("_images", [])
        reply["image"] = img
    return reply


def t_start(a):
    if solid_edge_running():
        return {"running": True, "note": "Solid Edge was already running."}
    cmd = ["bash", os.path.join(SE_ROOT, "start.sh")]
    if a.get("file"):
        cmd.append(win_path(a["file"]))
    subprocess.Popen(cmd, cwd=SE_ROOT, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
    wait_s = int(a.get("wait_s", 180))
    deadline = time.time() + wait_s
    last_err = None
    delay = 1.0
    while time.time() < deadline:
        time.sleep(min(delay, max(0.1, deadline - time.time())))
        delay = min(3.0, delay * 1.5)
        if not solid_edge_running():
            continue
        try:
            return {"running": True, "status": bridge.call("status", timeout=30)}
        except BridgeError as e:
            last_err = str(e)
            if not bridge.running():
                bridge.stop()
    return {"running": solid_edge_running(), "note": "Solid Edge is still starting (%s). Call \"status\" later." % (last_err or "no response")}


TOOLS = [
    ("status", t_status,
     "State of Solid Edge: version, environment, open documents (name, path, type, modified, modeling mode), and active document.",
     {}, []),
    ("start", t_start,
     "Starts Solid Edge (if not running) and waits until COM automation responds. Takes 1-3 minutes.",
     {"file": {"type": "string", "description": "optional: document to open immediately (macOS or Windows path)"},
      "wait_s": {"type": "integer", "description": "maximum wait time in seconds (default 180)"}}, []),
    ("open", t_open,
     "Opens a document (.par, .psm, .asm, .dft, STEP, etc.) and fits the view.",
     {"path": {"type": "string", "description": "macOS path (/Users/...) or Windows path (C:\\...)"}}, ["path"]),
    ("new", t_new,
     "Creates a new document and makes it active.",
     {"type": {"type": "string", "enum": ["part", "sheetmetal", "assembly", "draft"], "description": "default: part"},
      "template": {"type": "string", "description": "optional: template file"},
      "mode": {"type": "string", "enum": ["ordered", "synchronous"], "description": "optional for part/sheetmetal; API extrusions require \"ordered\""}}, []),
    ("save", t_save,
     "Saves the active document; with path, saves as a new file (Save As).",
     {"path": {"type": "string", "description": "optional: target path with matching extension (.par, .asm ...)"}}, []),
    ("export", t_export,
     "Exports a copy of the active document; format determined by extension: .stp/.step, .x_t, .igs, .stl, .jt, for drawings .pdf/.dxf/.dwg.",
     {"path": {"type": "string", "description": "target path, e.g. ~/Desktop/part.stp"}}, ["path"]),
    ("close", t_close,
     "Closes the active document.",
     {"save": {"type": "boolean", "description": "save beforehand (default false = discard changes)"}}, []),
    ("activate", t_activate,
     "Makes an open document active (name as shown in \"status\", e.g. block.par).",
     {"name": {"type": "string"}}, ["name"]),
    ("command", t_command,
     "Starts a Solid Edge command (Application.StartCommand). Find IDs/names with \"search_constants\".",
     {"id": {"type": "integer", "description": "command ID, e.g. 32810 (ISO view)"},
      "name": {"type": "string", "description": "or constant name, e.g. PartViewISOView"}}, []),
    ("view", t_view,
     "Changes the 3D view: standard view, fit, rotate, or zoom. Returns the new camera.",
     {"kind": {"type": "string", "enum": ["fit", "iso", "front", "back", "top", "bottom", "left", "right",
                                          "dimetric", "trimetric", "rotate", "zoom"]},
      "angle": {"type": "number", "description": "rotate: angle in degrees (default 45)"},
      "axis": {"type": "string", "enum": ["x", "y", "z"], "description": "rotate: model axis through model center (default z)"},
      "factor": {"type": "number", "description": "zoom: >1 zooms in, <1 zooms out"},
      "fit": {"type": "boolean", "description": "fit after standard view/rotate (default true)"}}, ["kind"]),
    ("camera", t_camera,
     "Reads the camera (eye, target, up vector in mm) and model range; with eye_mm, sets the camera.",
     {"eye_mm": _vec3(), "target_mm": _vec3(), "up": _vec3(), "perspective": {"type": "boolean"},
      "fit": {"type": "boolean"}}, []),
    ("feature_tree", t_tree,
     "Feature tree of the active part (name, system name, type, status) or components of an assembly.",
     {}, []),
    ("variables", t_variables,
     "Variables and dimensions of the active document (Variable Table): name, value (SI), value_mm for lengths, formula.",
     {"filter": {"type": "string", "description": "name pattern with * (default *)"}}, []),
    ("set_variable", t_set_variable,
     "Changes a variable or dimension (model is recomputed). Specify one of value_mm, value (SI), or formula.",
     {"name": {"type": "string"}, "value_mm": {"type": "number"}, "value": {"type": "number", "description": "SI units (m, rad)"},
      "formula": {"type": "string", "description": "e.g. \"V263 / 2\" or \"40 mm\""},
      "create": {"type": "boolean", "description": "create new user variable with formula if it does not exist"}}, ["name"]),
    ("extrude", t_extrude,
     "Sketches closed contours on a reference plane of the active part and extrudes them as a protrusion or cutout. "
     "Planes: xy (top), xz (front), yz (right), or number/name. Sketch coordinates in mm; inner contours become holes.",
     {"plane": {"type": "string", "description": "xy | xz | yz | number | name (default xy)"},
      "elements": {"type": "array", "items": ELEMENT_SCHEMA, "minItems": 1},
      "depth_mm": {"type": "number", "description": "extrusion depth in mm"},
      "kind": {"type": "string", "enum": ["protrusion", "cutout"], "description": "default protrusion"},
      "direction": {"type": "string", "enum": ["normal", "reverse", "symmetric"], "description": "normal = along plane normal"},
      "throughAll": {"type": "boolean", "description": "cutout only: through the entire part"}}, ["elements"]),
    ("search_constants", t_constants,
     "Searches Solid Edge API constants (constant.tlb), e.g. command IDs or enum values. Without filter/enum: list of all enums.",
     {"filter": {"type": "string", "description": "regular expression on constant name"},
      "enum": {"type": "string", "description": "regular expression on enum name, e.g. PartCommandConstants"},
      "max": {"type": "integer", "description": "max matches (default 200)"}}, []),
    ("image", t_image,
     "Renders the current 3D view via View.SaveAsImage. Returns the image directly; optionally saves to path (.png, .jpg, .bmp).",
     {"view": {"type": "string", "enum": ["fit", "iso", "front", "back", "top", "bottom", "left", "right", "dimetric", "trimetric"],
               "description": "optional: set and fit this view beforehand"},
      "width": {"type": "integer", "description": "pixels (default 1024)"},
      "height": {"type": "integer", "description": "pixels (default 768)"},
      "path": {"type": "string", "description": "optional: output file path"},
      "return_image": {"type": "boolean", "description": "include image in result (default true)"}}, []),
    ("window_image", t_window_image,
     "Captures the entire Solid Edge window from inside Edge.exe (bitblt or print).",
     {"mode": {"type": "string", "enum": ["bitblt", "print"], "description": "bitblt (default) or print (WM_PRINT)"},
      "max_width": {"type": "integer", "description": "downscale wider images to this width (default 1600)"},
      "path": {"type": "string", "description": "optional: output file path (.png, .jpg, .bmp)"},
      "return_image": {"type": "boolean", "description": "include image in result (default true)"}}, []),
    ("input", t_input,
     "Mouse and keyboard input in Solid Edge (SendInput or posted messages).",
     {"actions": {"type": "array", "minItems": 1, "items": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["move", "click", "rightclick", "dblclick", "down", "up", "drag", "key", "text", "wait"]},
         "x": {"type": "number"}, "y": {"type": "number"},
         "x2": {"type": "number"}, "y2": {"type": "number"},
         "button": {"type": "string", "enum": ["left", "right", "middle"]},
         "keys": {"type": "string", "description": "e.g. esc, enter, del, f3, ctrl+z, shift+tab, alt+f4"},
         "text": {"type": "string"},
         "ms": {"type": "integer"}}, "required": ["action"]}},
      "method": {"type": "string", "enum": ["sendinput", "post"], "description": "default sendinput"},
      "image_coords": {"type": "boolean"},
      "capture_after": {"type": "boolean"},
      "wait_ms": {"type": "integer"}}, ["actions"]),
    ("com_access", t_com,
     "Expert tool: reads/sets arbitrary properties or invokes methods on SolidEdge.Application via dotted path.",
     {"path": {"type": "string"},
      "args": {"type": "array"},
      "set": {"description": "value to assign to the last property segment"}}, ["path"]),
    ("bench", t_bench,
     "In-process 3D viewport benchmark: rotates the camera N times and measures View.Update() latency (median/mean/p95/max ms).",
     {"n": {"type": "integer", "description": "number of iterations (default 36)"},
      "angle": {"type": "number", "description": "rotation angle per step in degrees (default 10)"}}, []),
]
TOOL_INDEX = {name: fn for name, fn, _, _, _ in TOOLS}

INSTRUCTIONS = (
    "Controls Solid Edge 2026 (running under MetalSharp Wine 17.0 on macOS) via COM automation. "
    "Lengths in mm, angles in degrees, unless stated otherwise. Call \"status\" first; if Solid Edge is not running, call \"start\". "
    "Use \"image\" to inspect results; dimensions can also be checked via \"camera\", \"feature_tree\", \"variables\", or \"com_access\"."
)


def tool_list():
    return [{"name": name, "description": desc,
             "inputSchema": {"type": "object", "properties": props, "required": req}}
            for name, _, desc, props, req in TOOLS]


# ---------------------------------------------------------------- MCP / JSON-RPC

PROTOCOLS = ["2025-06-18", "2025-03-26", "2024-11-05"]


def send(msg):
    sys.stdout.write(json.dumps(msg, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def handle(msg):
    method = msg.get("method")
    mid = msg.get("id")
    params = msg.get("params") or {}
    if method == "initialize":
        wanted = params.get("protocolVersion")
        return {"protocolVersion": wanted if wanted in PROTOCOLS else PROTOCOLS[0],
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": "solidedge", "version": VERSION},
                "instructions": INSTRUCTIONS}
    if method == "ping":
        return {}
    if method == "tools/list":
        return {"tools": tool_list()}
    if method == "tools/call":
        name = params.get("name")
        fn = TOOL_INDEX.get(name)
        if fn is None:
            return {"content": [{"type": "text", "text": "Unknown tool: %s" % name}], "isError": True}
        try:
            result = add_mac_paths(fn(params.get("arguments") or {}))
            images = result.pop("_images", []) if isinstance(result, dict) else []
            text = result if isinstance(result, str) else json.dumps(result, ensure_ascii=False, indent=1)
            return {"content": images + [{"type": "text", "text": text}], "isError": False}
        except (BridgeError, KeyError, ValueError, subprocess.SubprocessError, OSError) as e:
            text = "Missing parameter: %s" % e if isinstance(e, KeyError) else str(e)
            return {"content": [{"type": "text", "text": text}], "isError": True}
    if mid is not None:
        raise LookupError(method)
    return None


def main():
    if "--test" in sys.argv:
        i = sys.argv.index("--test")
        name = sys.argv[i + 1]
        args = json.loads(sys.argv[i + 2]) if len(sys.argv) > i + 2 else {}
        try:
            result = add_mac_paths(TOOL_INDEX[name](args))
            if isinstance(result, dict) and "_images" in result:
                result["_images"] = ["%s, %d chars Base64" % (b["mimeType"], len(b["data"])) for b in result["_images"]]
            print(json.dumps(result, ensure_ascii=False, indent=1))
        except BridgeError as e:
            print("Error:", e)
            sys.exit(1)
        finally:
            bridge.stop()
        return
    try:
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except ValueError:
                send({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "Parse error"}})
                continue
            if not isinstance(msg, dict) or "method" not in msg:
                continue
            try:
                result = handle(msg)
                if msg.get("id") is not None:
                    send({"jsonrpc": "2.0", "id": msg["id"], "result": result})
            except LookupError as e:
                send({"jsonrpc": "2.0", "id": msg.get("id"), "error": {"code": -32601, "message": "Method not found: %s" % e}})
            except Exception as e:
                log("Error:", repr(e))
                send({"jsonrpc": "2.0", "id": msg.get("id"), "error": {"code": -32603, "message": str(e)}})
    finally:
        bridge.stop()


if __name__ == "__main__":
    main()
