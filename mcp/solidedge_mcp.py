#!/usr/bin/env python3
"""MCP server for Solid Edge 2026 under Wine (macOS).

Speaks MCP over stdio (JSON-RPC, one message per line) and forwards calls to the
bridge/sebridge.exe bridge. The bridge runs persistently in Wine, attaches to the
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

HIER = os.path.dirname(os.path.abspath(__file__))
SE_ROOT = os.environ.get("SE_ROOT") or os.path.dirname(HIER)
BRIDGE_CS = os.path.join(HIER, "bridge", "sebridge.cs")
BRIDGE_EXE = os.path.join(HIER, "bridge", "sebridge.exe")
LOG = os.path.join(HIER, "bridge", "sebridge.log")
CSC = r"C:\windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
VERSION = "0.1.0"


def log(*teile):
    print("[solidedge-mcp]", *teile, file=sys.stderr, flush=True)


# ---------------------------------------------------------------- Environment / Paths

_env = None


def wine_env():
    """Load environment from env.sh (WINE, WINEPREFIX, WINEMSYNC ...) - must match the running wineserver."""
    global _env
    if _env is None:
        skript = 'source "$1/env.sh" >/dev/null 2>&1; env -0'
        roh = subprocess.run(["bash", "-c", skript, "bash", SE_ROOT], capture_output=True, check=True).stdout
        _env = dict(z.split("=", 1) for z in roh.decode("utf-8", "replace").split("\0") if "=" in z)
        _env["WINEDEBUG"] = "-all"
    return _env


def prefix():
    return wine_env().get("WINEPREFIX", os.path.join(SE_ROOT, "prefix"))


def win_pfad(p):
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


def mac_pfad(p):
    """Windows path -> macOS path (for return values)."""
    if not isinstance(p, str):
        return p
    m = re.match(r"^([A-Za-z]):\\(.*)$", p)
    if not m:
        return p
    laufwerk, rest = m.group(1).lower(), m.group(2).replace("\\", "/")
    if laufwerk == "z":
        return "/" + rest
    if laufwerk == "c":
        return os.path.join(prefix(), "drive_c", rest)
    return p


def mac_pfade_ergaenzen(obj):
    """Adds a "pfad_mac" field to every "pfad" field containing a Windows path."""
    if isinstance(obj, dict):
        neu = {}
        for k, v in obj.items():
            neu[k] = mac_pfade_ergaenzen(v)
            if k == "pfad" and isinstance(v, str) and re.match(r"^[A-Za-z]:\\", v):
                neu["pfad_mac"] = mac_pfad(v)
        return neu
    if isinstance(obj, list):
        return [mac_pfade_ergaenzen(x) for x in obj]
    return obj


def solid_edge_laeuft():
    return subprocess.run(["pgrep", "-qf", r"Program[/\\]Edge\.exe"]).returncode == 0


# ---------------------------------------------------------------- Bridge

class BrueckenFehler(Exception):
    pass


class Bruecke:
    def __init__(self):
        self.proc = None
        self.antworten = queue.Queue()
        self.naechste_id = 0
        self.sperre = threading.Lock()

    def uebersetzen(self):
        if os.path.exists(BRIDGE_EXE) and os.path.getmtime(BRIDGE_EXE) >= os.path.getmtime(BRIDGE_CS):
            return
        log("compiling bridge ...")
        env = wine_env()
        aufruf = [env["WINE"], CSC, "/nologo", "/r:System.Web.Extensions.dll", "/r:Microsoft.CSharp.dll",
                  "/out:" + win_pfad(BRIDGE_EXE), win_pfad(BRIDGE_CS)]
        r = subprocess.run(aufruf, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=300)
        ausgabe = r.stdout.decode("utf-8", "replace")
        fehler = [z for z in ausgabe.splitlines() if "error" in z]
        if fehler or not os.path.exists(BRIDGE_EXE):
            raise BrueckenFehler("Failed to compile bridge:\n" + ausgabe)

    def _leser(self, proc):
        for zeile in proc.stdout:
            zeile = zeile.decode("utf-8", "replace").strip()
            if not zeile.startswith("{"):
                continue
            try:
                self.antworten.put(json.loads(zeile))
            except ValueError:
                log("unreadable line:", zeile[:200])
        self.antworten.put(None)   # process exited

    def laeuft(self):
        return self.proc is not None and self.proc.poll() is None

    def starten(self):
        if self.laeuft():
            return
        if not solid_edge_laeuft():
            raise BrueckenFehler("Solid Edge is not running. Open it first using the \"starten\" tool (or ./start.sh).")
        self.uebersetzen()
        env = wine_env()
        self.antworten = queue.Queue()
        with open(LOG, "ab") as logdatei:
            self.proc = subprocess.Popen([env["WINE"], win_pfad(BRIDGE_EXE)], env=env, cwd=SE_ROOT,
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=logdatei,
                                         start_new_session=True)
        threading.Thread(target=self._leser, args=(self.proc,), daemon=True).start()
        try:
            erste = self.antworten.get(timeout=60)
        except queue.Empty:
            erste = None
        if not erste or not erste.get("bereit"):
            self.stoppen()
            raise BrueckenFehler("Bridge failed to start (see %s)." % LOG)

    def stoppen(self):
        if self.proc is None:
            return
        try:
            if self.proc.poll() is None:
                try:
                    self.proc.stdin.write(b'{"cmd":"beenden"}\n')
                    self.proc.stdin.flush()
                    self.proc.wait(timeout=5)
                except Exception:
                    pass
            if self.proc.poll() is None:
                self.proc.kill()
        finally:
            self.proc = None

    def aufruf(self, cmd, args=None, timeout=120):
        with self.sperre:
            for versuch in range(2):
                self.starten()
                self.naechste_id += 1
                rid = self.naechste_id
                try:
                    self.proc.stdin.write((json.dumps({"id": rid, "cmd": cmd, "args": args or {}}) + "\n").encode())
                    self.proc.stdin.flush()
                except (BrokenPipeError, OSError):
                    self.stoppen()
                    continue
                ende = time.time() + timeout
                while True:
                    try:
                        antwort = self.antworten.get(timeout=max(0.1, ende - time.time()))
                    except queue.Empty:
                        # Solid Edge is hanging (e.g. open dialog) - discard bridge, next call restarts it.
                        self.stoppen()
                        raise BrueckenFehler("No response from Solid Edge after %d s (open dialog?)." % timeout)
                    if antwort is None:
                        self.stoppen()
                        break   # process gone -> restart once
                    if antwort.get("id") == rid:
                        if antwort.get("ok"):
                            return antwort.get("result")
                        raise BrueckenFehler(antwort.get("error") or "unknown error")
            raise BrueckenFehler("Bridge exited unexpectedly (see %s)." % LOG)


bruecke = Bruecke()


# ---------------------------------------------------------------- Tools

def _vec3():
    return {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}


ELEMENT_SCHEMA = {
    "type": "object",
    "properties": {
        "typ": {"type": "string", "enum": ["rechteck", "kreis", "polygon"]},
        "x": {"type": "number", "description": "rechteck: bottom-left corner (or center if zentriert=true), kreis: center; mm"},
        "y": {"type": "number", "description": "same as x; mm"},
        "breite": {"type": "number", "description": "rechteck: width in mm"},
        "hoehe": {"type": "number", "description": "rechteck: height in mm"},
        "zentriert": {"type": "boolean", "description": "rechteck: x/y is the center"},
        "radius": {"type": "number", "description": "kreis: radius in mm"},
        "durchmesser": {"type": "number", "description": "kreis: diameter in mm (instead of radius)"},
        "punkte": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                   "description": "polygon: vertices [[x,y],...] in mm, automatically closed"},
    },
    "required": ["typ"],
}


def t_status(a):
    return bruecke.aufruf("status")


def t_oeffnen(a):
    return bruecke.aufruf("oeffnen", {"pfad": win_pfad(a["pfad"])}, timeout=300)


def t_neu(a):
    args = {"typ": a.get("typ", "teil")}
    if a.get("vorlage"):
        args["vorlage"] = win_pfad(a["vorlage"])
    if a.get("modus"):
        args["modus"] = a["modus"]
    return bruecke.aufruf("neu", args, timeout=180)


def t_speichern(a):
    args = {"pfad": win_pfad(a["pfad"])} if a.get("pfad") else {}
    return bruecke.aufruf("speichern", args, timeout=300)


def t_exportieren(a):
    pfad = os.path.abspath(os.path.expanduser(a["pfad"])) if not re.match(r"^[A-Za-z]:", a["pfad"]) else a["pfad"]
    if pfad.startswith("/"):
        os.makedirs(os.path.dirname(pfad), exist_ok=True)
    return bruecke.aufruf("exportieren", {"pfad": win_pfad(pfad)}, timeout=600)


def t_schliessen(a):
    return bruecke.aufruf("schliessen", {"speichern": bool(a.get("speichern", False))}, timeout=120)


def t_aktivieren(a):
    return bruecke.aufruf("aktivieren", {"name": a["name"]})


def t_befehl(a):
    if "id" not in a and "name" not in a:
        raise BrueckenFehler("specify id or name")
    return bruecke.aufruf("befehl", {"name": str(a.get("name") or a.get("id"))})


def t_ansicht(a):
    return bruecke.aufruf("ansicht", a)


def t_bench(a):
    return bruecke.aufruf("bench", a, timeout=300)


def t_kamera(a):
    return bruecke.aufruf("kamera", a)


def t_baum(a):
    return bruecke.aufruf("baum")


def t_variablen(a):
    return bruecke.aufruf("variablen", {"filter": a.get("filter", "*")})


def t_variable_setzen(a):
    return bruecke.aufruf("variable_setzen", a, timeout=180)


def t_extrusion(a):
    return bruecke.aufruf("extrusion", a, timeout=300)


def t_konstanten(a):
    return bruecke.aufruf("konstanten", a)


def t_com(a):
    return bruecke.aufruf("com", a, timeout=300)


BILDTYPEN = {".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".bmp": "image/bmp"}


def t_bild(a):
    """Saves the current 3D view as an image (View.SaveAsImage) and returns it to the client."""
    if a.get("ansicht"):
        bruecke.aufruf("ansicht", {"art": a["ansicht"]})
    ziel = a.get("pfad")
    if ziel:
        ziel = os.path.abspath(os.path.expanduser(ziel))
        os.makedirs(os.path.dirname(ziel), exist_ok=True)
    else:
        ordner = os.path.join(tempfile.gettempdir(), "solidedge-mcp")
        os.makedirs(ordner, exist_ok=True)
        ziel = os.path.join(ordner, "ansicht-%d.png" % int(time.time() * 1000))
    endung = os.path.splitext(ziel)[1].lower()
    if endung not in BILDTYPEN:
        raise BrueckenFehler("Choose image format via extension: .png, .jpg, or .bmp")
    breite, hoehe = int(a.get("breite", 1024)), int(a.get("hoehe", 768))
    info = bruecke.aufruf("bild", {"pfad": win_pfad(ziel), "breite": breite, "hoehe": hoehe}, timeout=180)
    if not os.path.exists(ziel) or os.path.getsize(ziel) == 0:
        raise BrueckenFehler("Solid Edge did not write an image (%s)." % json.dumps(info, ensure_ascii=False))
    ergebnis = {"pfad_mac": ziel, "breite": breite, "hoehe": hoehe, "bytes": os.path.getsize(ziel)}
    if a.get("zurueckgeben", True):
        with open(ziel, "rb") as f:
            ergebnis["_bilder"] = [{"type": "image", "mimeType": BILDTYPEN[endung],
                                    "data": base64.b64encode(f.read()).decode("ascii")}]
        if not a.get("pfad"):
            os.remove(ziel)   # returned only, not saved
            ergebnis["pfad_mac"] = None
    return ergebnis


CAPTURE_QUELLE = os.path.join(HIER, "capture")
CAPTURE_PROTOKOLL = 2   # same as PROTOKOLL in capture/secapture.c
CAPTURE_DLL = "secapture-v%d.dll" % CAPTURE_PROTOKOLL
letzte_skalierung = 1.0   # downscaling factor of the last window image (for eingabe with bildkoordinaten)


def capture_installieren():
    """Copy DLL + injector to C:\\secapture in the prefix (like capture/install.sh)."""
    ziel = os.path.join(prefix(), "drive_c", "secapture")
    os.makedirs(ziel, exist_ok=True)
    for name in (CAPTURE_DLL, "secapture-inject.exe"):
        q, z = os.path.join(CAPTURE_QUELLE, name), os.path.join(ziel, name)
        if not os.path.exists(q):
            raise BrueckenFehler("%s is missing - run mcp/capture/build.sh first." % q)
        if not os.path.exists(z) or os.path.getmtime(z) < os.path.getmtime(q):
            try:
                with open(q, "rb") as fq, open(z, "wb") as fz:
                    fz.write(fq.read())
            except OSError:
                pass   # DLL is loaded and locked in Edge.exe - keep using the existing one
    return ziel


def _warten(bedingung, sekunden):
    ende = time.time() + sekunden
    while time.time() < ende:
        if bedingung():
            return True
        time.sleep(0.05)
    return bedingung()


def capture_anfordern(zeilen, ergebnis, timeout=30):
    """Sends a request to the DLL in Edge.exe (loads it if needed) and waits for the result file.
    zeilen: type, mode/method, followed by actions; ergebnis: macOS path inside C:\\secapture."""
    if not solid_edge_laeuft():
        raise BrueckenFehler("Solid Edge is not running.")
    ordner = capture_installieren()
    anforderung = os.path.join(ordner, "anforderung-v%d" % CAPTURE_PROTOKOLL)
    win_ergebnis = "C:\\secapture\\" + os.path.basename(ergebnis)
    inhalt = "\n".join([zeilen[0], zeilen[1], win_ergebnis] + list(zeilen[2:])) + "\n"
    with open(anforderung + ".neu", "w", encoding="utf-8") as f:
        f.write(inhalt)
    os.replace(anforderung + ".neu", anforderung)
    if not _warten(lambda: not os.path.exists(anforderung), 1.0):
        # Not acknowledged yet: load the DLL into Edge.exe (needed once per Solid Edge session).
        env = wine_env()
        r = subprocess.run([env["WINE"], "C:\\secapture\\secapture-inject.exe", "C:\\secapture\\" + CAPTURE_DLL],
                           env=env, cwd=SE_ROOT, stdin=subprocess.DEVNULL, capture_output=True, timeout=120)
        if not _warten(lambda: not os.path.exists(anforderung), 5):
            try:
                os.remove(anforderung)
            except OSError:
                pass
            raise BrueckenFehler("DLL in Edge.exe is not responding. Injector: %s" %
                                 r.stdout.decode("utf-8", "replace").strip())
    if not _warten(lambda: os.path.exists(ergebnis) or os.path.exists(ergebnis + ".err"), timeout):
        raise BrueckenFehler("No response from Edge.exe after %d s." % timeout)
    if os.path.exists(ergebnis + ".err"):
        with open(ergebnis + ".err", encoding="utf-8", errors="replace") as f:
            meldung = f.read()
        os.remove(ergebnis + ".err")
        raise BrueckenFehler("Error in Edge.exe: " + meldung)


def t_fenster_bild(a):
    """Image of the entire Solid Edge window, captured inside Edge.exe itself (capture/secapture.c)."""
    global letzte_skalierung
    stempel = int(time.time() * 1000)
    bmp = os.path.join(prefix(), "drive_c", "secapture", "fenster-%d.bmp" % stempel)
    modus = "print" if a.get("modus") == "print" else "bitblt"
    capture_anfordern(["bild", modus], bmp)

    max_breite = int(a.get("max_breite", 1600))
    ziel = os.path.abspath(os.path.expanduser(a["pfad"])) if a.get("pfad") else os.path.join(
        tempfile.gettempdir(), "solidedge-mcp", "fenster-%d.png" % stempel)
    os.makedirs(os.path.dirname(ziel), exist_ok=True)
    endung = os.path.splitext(ziel)[1].lower()
    fmt = {".png": "png", ".jpg": "jpeg", ".jpeg": "jpeg", ".bmp": "bmp"}.get(endung)
    if not fmt:
        os.remove(bmp)
        raise BrueckenFehler("Choose image format via extension: .png, .jpg, or .bmp")
    breite = hoehe = None
    try:
        info = subprocess.run(["sips", "-g", "pixelWidth", "-g", "pixelHeight", bmp], capture_output=True, text=True).stdout
        breite = int(re.search(r"pixelWidth: (\d+)", info).group(1))
        hoehe = int(re.search(r"pixelHeight: (\d+)", info).group(1))
        aufruf = ["sips", "-s", "format", fmt]
        if breite > max_breite:
            aufruf += ["--resampleWidth", str(max_breite)]
        subprocess.run(aufruf + [bmp, "--out", ziel], capture_output=True, check=True)
    finally:
        os.remove(bmp)
    letzte_skalierung = min(1.0, float(max_breite) / breite) if breite else 1.0
    ergebnis = {"pfad_mac": ziel, "fenster_px": [breite, hoehe], "skalierung": round(letzte_skalierung, 4),
                "modus": modus, "bytes": os.path.getsize(ziel)}
    if a.get("zurueckgeben", True):
        with open(ziel, "rb") as f:
            ergebnis["_bilder"] = [{"type": "image", "mimeType": BILDTYPEN[endung],
                                    "data": base64.b64encode(f.read()).decode("ascii")}]
        if not a.get("pfad"):
            os.remove(ziel)
            ergebnis["pfad_mac"] = None
    return ergebnis


def _aktion_zeile(akt, faktor):
    """Translate an action (dict) into a line of the DLL protocol."""
    art = str(akt.get("aktion", "")).lower()
    taste = str(akt.get("taste", "") or "")

    def xy(kx="x", ky="y"):
        if kx not in akt or ky not in akt:
            raise BrueckenFehler("Action %s requires %s and %s" % (art, kx, ky))
        return "%d %d" % (round(float(akt[kx]) / faktor), round(float(akt[ky]) / faktor))

    if art in ("move", "bewegen"):
        return "move " + xy()
    if art in ("click", "klick", "klicken"):
        return ("click %s %s" % (xy(), taste)).strip()
    if art in ("rechtsklick", "rightclick"):
        return "click %s right" % xy()
    if art in ("dblclick", "doppelklick"):
        return ("dblclick %s %s" % (xy(), taste)).strip()
    if art in ("down", "druecken"):
        return ("down %s %s" % (xy(), taste)).strip()
    if art in ("up", "loslassen"):
        return ("up %s %s" % (xy(), taste)).strip()
    if art in ("drag", "ziehen"):
        return ("drag %s %s %s" % (xy(), xy("x2", "y2"), taste)).strip()
    if art in ("key", "taste", "tasten"):
        kombi = str(akt.get("tasten") or akt.get("taste") or "").replace(" ", "")
        if not kombi:
            raise BrueckenFehler("Action taste requires \"tasten\", e.g. esc or strg+z")
        return "key " + kombi.lower()
    if art == "text":
        return "text " + str(akt.get("text", "")).replace("\n", " ")
    if art in ("wait", "warten"):
        return "wait %d" % int(akt.get("ms", 200))
    raise BrueckenFehler("Unknown action: %s" % art)


def t_eingabe(a):
    """Execute mouse/keyboard input in Edge.exe (SendInput or posted window messages)."""
    aktionen = a.get("aktionen") or []
    if isinstance(aktionen, dict):
        aktionen = [aktionen]
    if not aktionen:
        raise BrueckenFehler("aktionen is missing")
    faktor = letzte_skalierung if a.get("bildkoordinaten") else 1.0
    zeilen = [_aktion_zeile(x, faktor) for x in aktionen]
    methode = "post" if a.get("methode") == "post" else "sendinput"
    ergebnis = os.path.join(prefix(), "drive_c", "secapture", "eingabe-%d.txt" % int(time.time() * 1000))
    dauer = sum(int(x.get("ms", 0)) for x in aktionen if str(x.get("aktion")).lower() in ("wait", "warten")) / 1000.0
    capture_anfordern(["eingabe", methode] + zeilen, ergebnis, timeout=30 + int(dauer))
    with open(ergebnis, encoding="utf-8", errors="replace") as f:
        protokoll = f.read().strip()
    os.remove(ergebnis)
    antwort = {"methode": methode, "protokoll": protokoll.splitlines()}
    if a.get("danach_bild", False):
        time.sleep(int(a.get("warten_ms", 500)) / 1000.0)
        bild = t_fenster_bild({"max_breite": a.get("max_breite", 1600)})
        antwort["_bilder"] = bild.pop("_bilder", [])
        antwort["bild"] = bild
    return antwort


def t_starten(a):
    if solid_edge_laeuft():
        return {"laeuft": True, "hinweis": "Solid Edge was already running."}
    aufruf = ["bash", os.path.join(SE_ROOT, "start.sh")]
    if a.get("datei"):
        aufruf.append(win_pfad(a["datei"]))
    subprocess.Popen(aufruf, cwd=SE_ROOT, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
    warte = int(a.get("warten_s", 180))
    ende = time.time() + warte
    letzter = None
    while time.time() < ende:
        time.sleep(5)
        if not solid_edge_laeuft():
            continue
        try:
            return {"laeuft": True, "status": bruecke.aufruf("status", timeout=30)}
        except BrueckenFehler as e:
            letzter = str(e)
            bruecke.stoppen()
    return {"laeuft": solid_edge_laeuft(), "hinweis": "Solid Edge is still starting (%s). Call \"status\" later." % (letzter or "no response")}


TOOLS = [
    ("status", t_status,
     "State of Solid Edge: version, environment, open documents (name, path, type, modified, modeling mode), and active document.",
     {}, []),
    ("starten", t_starten,
     "Starts Solid Edge (if not running) and waits until automation responds. Takes 1-3 minutes.",
     {"datei": {"type": "string", "description": "optional: document to open immediately (macOS or Windows path)"},
      "warten_s": {"type": "integer", "description": "maximum wait time in seconds (default 180)"}}, []),
    ("oeffnen", t_oeffnen,
     "Opens a document (.par, .psm, .asm, .dft, also STEP etc.) and fits the view. Example: C:\\Program Files\\Siemens\\Solid Edge 2026\\Training\\block.par",
     {"pfad": {"type": "string", "description": "macOS path (/Users/...) or Windows path (C:\\...)"}}, ["pfad"]),
    ("neu", t_neu,
     "Creates a new document and makes it active.",
     {"typ": {"type": "string", "enum": ["teil", "blech", "baugruppe", "zeichnung"], "description": "default: teil"},
      "vorlage": {"type": "string", "description": "optional: template file"},
      "modus": {"type": "string", "enum": ["geordnet", "synchron"], "description": "optional for part/sheet metal; extrusions via the API require \"geordnet\""}}, []),
    ("speichern", t_speichern,
     "Saves the active document; with pfad, saves as a new file (Save As).",
     {"pfad": {"type": "string", "description": "optional: target path with matching extension (.par, .asm ...)"}}, []),
    ("exportieren", t_exportieren,
     "Exports a copy of the active document; format determined by extension: .stp/.step, .x_t, .igs, .stl, .jt, for drawings .pdf/.dxf/.dwg.",
     {"pfad": {"type": "string", "description": "target path, e.g. ~/Desktop/part.stp"}}, ["pfad"]),
    ("schliessen", t_schliessen,
     "Closes the active document.",
     {"speichern": {"type": "boolean", "description": "save beforehand (default false = discard changes)"}}, []),
    ("aktivieren", t_aktivieren,
     "Makes an open document active (name as shown in \"status\", e.g. block.par).",
     {"name": {"type": "string"}}, ["name"]),
    ("befehl", t_befehl,
     "Starts a Solid Edge command as from the menu (Application.StartCommand). Interactive commands wait for UI input afterwards. Find IDs/names with \"konstanten_suchen\" (enums *CommandConstants).",
     {"id": {"type": "integer", "description": "command ID, e.g. 32810 (ISO view)"},
      "name": {"type": "string", "description": "or constant name, e.g. PartViewISOView"}}, []),
    ("ansicht", t_ansicht,
     "Changes the 3D view: standard view, fit, rotate, or zoom. Returns the new camera.",
     {"art": {"type": "string", "enum": ["einpassen", "iso", "vorne", "hinten", "oben", "unten", "links", "rechts",
                                          "dimetrisch", "trimetrisch", "drehen", "zoom"]},
      "winkel": {"type": "number", "description": "drehen: angle in degrees (default 45)"},
      "achse": {"type": "string", "enum": ["x", "y", "z"], "description": "drehen: model axis through model center (default z)"},
      "faktor": {"type": "number", "description": "zoom: >1 zooms in, <1 zooms out"},
      "einpassen": {"type": "boolean", "description": "fit after standard view/rotate (default true)"}}, ["art"]),
    ("kamera", t_kamera,
     "Reads the camera (eye, target, up vector in mm) and model range; with auge_mm, sets the camera.",
     {"auge_mm": _vec3(), "ziel_mm": _vec3(), "oben": _vec3(), "perspektive": {"type": "boolean"},
      "einpassen": {"type": "boolean"}}, []),
    ("feature_baum", t_baum,
     "Feature tree of the active part (name, system name, type, status) or components of an assembly.",
     {}, []),
    ("variablen", t_variablen,
     "Variables and dimensions of the active document (Variable Table): name, value (SI), wert_mm for lengths, formula.",
     {"filter": {"type": "string", "description": "name pattern with * (default *)"}}, []),
    ("variable_setzen", t_variable_setzen,
     "Changes a variable or dimension (model is recomputed). Specify exactly one of wert_mm, wert (SI), or formel.",
     {"name": {"type": "string"}, "wert_mm": {"type": "number"}, "wert": {"type": "number", "description": "SI units (m, rad)"},
      "formel": {"type": "string", "description": "e.g. \"V263 / 2\" or \"40 mm\""},
      "anlegen": {"type": "boolean", "description": "create new user variable with formel if it does not exist"}}, ["name"]),
    ("extrusion", t_extrusion,
     "Sketches closed contours on a reference plane of the active part and extrudes them: as a protrusion (material, the first protrusion creates the body) or as a cutout. "
     "Planes: xy (top), xz (front), yz (right), or number/name. Sketch coordinates in mm; on xz, y corresponds to the model Z axis. "
     "Inner contours (e.g. circle inside rectangle) become holes. Switches the part to ordered mode if needed.",
     {"ebene": {"type": "string", "description": "xy | xz | yz | number | name (default xy)"},
      "elemente": {"type": "array", "items": ELEMENT_SCHEMA, "minItems": 1},
      "tiefe_mm": {"type": "number", "description": "extrusion depth in mm"},
      "art": {"type": "string", "enum": ["aufsatz", "ausschnitt"], "description": "default aufsatz"},
      "richtung": {"type": "string", "enum": ["normal", "umgekehrt", "symmetrisch"], "description": "normal = in the direction of the plane normal"},
      "durch_alles": {"type": "boolean", "description": "cutout only: through the entire part (tiefe_mm omitted)"}}, ["elemente"]),
    ("konstanten_suchen", t_konstanten,
     "Searches the Solid Edge API constants (constant.tlb), e.g. command IDs (filter \"^PartView\") or enum values. Without filter/aufzaehlung: list of all enums.",
     {"filter": {"type": "string", "description": "regular expression on the constant name"},
      "aufzaehlung": {"type": "string", "description": "regular expression on the enum name, e.g. PartCommandConstants"},
      "max": {"type": "integer", "description": "max matches (default 200)"}}, []),
    ("bild", t_bild,
     "Image of the current 3D view (shaded, with edges) via View.SaveAsImage - for inspecting modeling steps. "
     "Returns the image directly; with pfad it is also saved (.png, .jpg, .bmp). Optionally select a standard view beforehand.",
     {"ansicht": {"type": "string", "enum": ["einpassen", "iso", "vorne", "hinten", "oben", "unten", "links", "rechts", "dimetrisch", "trimetrisch"],
                  "description": "optional: set (and fit) this view beforehand"},
      "breite": {"type": "integer", "description": "pixels (default 1024)"},
      "hoehe": {"type": "integer", "description": "pixels (default 768)"},
      "pfad": {"type": "string", "description": "optional: file path where the image should be kept"},
      "zurueckgeben": {"type": "boolean", "description": "include image in the result (default true)"}}, []),
    ("fenster_bild", t_fenster_bild,
     "Screenshot of the entire Solid Edge window as seen by the user: ribbon, view cube, highlights, "
     "open dialogs, menus, and tooltips. Captured inside Edge.exe itself (on first call per session, a small DLL is loaded for this). "
     "For pure model images, \"bild\" is sharper.",
     {"modus": {"type": "string", "enum": ["bitblt", "print"], "description": "bitblt (default): copy window contents; print: have window draw itself via WM_PRINT"},
      "max_breite": {"type": "integer", "description": "larger images are scaled down to this width (default 1600)"},
      "pfad": {"type": "string", "description": "optional: file path where the image should be kept (.png, .jpg, .bmp)"},
      "zurueckgeben": {"type": "boolean", "description": "include image in the result (default true)"}}, []),
    ("eingabe", t_eingabe,
     "Mouse and keyboard input in Solid Edge like a user (for reproducing UI issues). Coordinates in pixels relative "
     "to the top-left corner of the window, as shown by \"fenster_bild\" (set bildkoordinaten=true for scaled-down images). "
     "Runs in Edge.exe; default SendInput (real input incl. hover/capture/context menu, moves mouse cursor), fallback "
     "methode=post (messages directly to the window under the point). With danach_bild, a window image is returned right after.",
     {"aktionen": {"type": "array", "minItems": 1, "items": {"type": "object", "properties": {
         "aktion": {"type": "string", "enum": ["bewegen", "klick", "rechtsklick", "doppelklick", "druecken", "loslassen",
                                               "ziehen", "taste", "text", "warten"]},
         "x": {"type": "number"}, "y": {"type": "number"},
         "x2": {"type": "number", "description": "ziehen: end point"}, "y2": {"type": "number"},
         "taste": {"type": "string", "enum": ["links", "rechts", "mitte"], "description": "mouse button (default links)"},
         "tasten": {"type": "string", "description": "taste: e.g. esc, enter, entf, f3, strg+z, umschalt+tab, alt+f4"},
         "text": {"type": "string", "description": "text: characters to type"},
         "ms": {"type": "integer", "description": "warten: milliseconds"}}, "required": ["aktion"]}},
      "methode": {"type": "string", "enum": ["sendinput", "post"], "description": "default sendinput"},
      "bildkoordinaten": {"type": "boolean", "description": "x/y come from the scaled-down last window image"},
      "danach_bild": {"type": "boolean", "description": "return a window image after the input"},
      "warten_ms": {"type": "integer", "description": "wait time before capturing the image (default 500)"}}, ["aktionen"]),
    ("com_zugriff", t_com,
     "Expert tool: reads or sets arbitrary properties or invokes methods of the Solid Edge API via a path starting from Application, "
     "e.g. \"ActiveDocument.Models.Item(1).Body.Volume\" (SI units). Arguments in parentheses as JSON literals. COM objects are summarized with Name/Count/Type.",
     {"pfad": {"type": "string"},
      "argumente": {"type": "array", "description": "optional: arguments for the last path segment (instead of parentheses)"},
      "setzen": {"description": "optional: value assigned to the last path segment (property)"}}, ["pfad"]),
    ("bench", t_bench,
     "In-process 3D viewport benchmark: rotates the camera N times and measures View.Update() latency (median/mean/p95/max ms).",
     {"n": {"type": "integer", "description": "number of iterations (default 36)"},
      "winkel": {"type": "number", "description": "rotation angle per step in degrees (default 10)"}}, []),
]
TOOL_INDEX = {name: fn for name, fn, _, _, _ in TOOLS}

ANLEITUNG = (
    "Controls Solid Edge 2026 (running under Wine on this Mac) via COM automation. "
    "Lengths in mm, angles in degrees, unless stated otherwise. Call \"status\" first; if Solid Edge is not running, call \"starten\". "
    "Use \"bild\" to inspect the result; dimensions can also be checked via \"kamera\" (model range), \"feature_baum\", \"variablen\", "
    "or \"com_zugriff\", e.g. ActiveDocument.Models.Item(1).Body.Volume."
)


def tool_liste():
    return [{"name": name, "description": beschr,
             "inputSchema": {"type": "object", "properties": props, "required": pflicht}}
            for name, _, beschr, props, pflicht in TOOLS]


# ---------------------------------------------------------------- MCP / JSON-RPC

PROTOKOLLE = ["2025-06-18", "2025-03-26", "2024-11-05"]


def senden(nachricht):
    sys.stdout.write(json.dumps(nachricht, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def behandeln(msg):
    methode = msg.get("method")
    mid = msg.get("id")
    params = msg.get("params") or {}
    if methode == "initialize":
        gewuenscht = params.get("protocolVersion")
        return {"protocolVersion": gewuenscht if gewuenscht in PROTOKOLLE else PROTOKOLLE[0],
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": "solidedge", "version": VERSION},
                "instructions": ANLEITUNG}
    if methode == "ping":
        return {}
    if methode == "tools/list":
        return {"tools": tool_liste()}
    if methode == "tools/call":
        name = params.get("name")
        fn = TOOL_INDEX.get(name)
        if fn is None:
            return {"content": [{"type": "text", "text": "Unknown tool: %s" % name}], "isError": True}
        try:
            ergebnis = mac_pfade_ergaenzen(fn(params.get("arguments") or {}))
            bilder = ergebnis.pop("_bilder", []) if isinstance(ergebnis, dict) else []
            text = ergebnis if isinstance(ergebnis, str) else json.dumps(ergebnis, ensure_ascii=False, indent=1)
            return {"content": bilder + [{"type": "text", "text": text}], "isError": False}
        except (BrueckenFehler, KeyError, ValueError, subprocess.SubprocessError, OSError) as e:
            text = "Missing parameter: %s" % e if isinstance(e, KeyError) else str(e)
            return {"content": [{"type": "text", "text": text}], "isError": True}
    if mid is not None:
        raise LookupError(methode)
    return None   # notification (notifications/initialized etc.)


def main():
    if "--test" in sys.argv:   # Quick test without MCP client: python3 solidedge_mcp.py --test status
        i = sys.argv.index("--test")
        name = sys.argv[i + 1]
        args = json.loads(sys.argv[i + 2]) if len(sys.argv) > i + 2 else {}
        try:
            ergebnis = mac_pfade_ergaenzen(TOOL_INDEX[name](args))
            if isinstance(ergebnis, dict) and "_bilder" in ergebnis:
                ergebnis["_bilder"] = ["%s, %d chars Base64" % (b["mimeType"], len(b["data"])) for b in ergebnis["_bilder"]]
            print(json.dumps(ergebnis, ensure_ascii=False, indent=1))
        except BrueckenFehler as e:
            print("Error:", e)
            sys.exit(1)
        finally:
            bruecke.stoppen()
        return
    try:
        for zeile in sys.stdin:
            zeile = zeile.strip()
            if not zeile:
                continue
            try:
                msg = json.loads(zeile)
            except ValueError:
                senden({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "Parse error"}})
                continue
            if not isinstance(msg, dict) or "method" not in msg:
                continue   # client responses to own requests do not occur here
            try:
                ergebnis = behandeln(msg)
                if msg.get("id") is not None:
                    senden({"jsonrpc": "2.0", "id": msg["id"], "result": ergebnis})
            except LookupError as e:
                senden({"jsonrpc": "2.0", "id": msg.get("id"), "error": {"code": -32601, "message": "Method not found: %s" % e}})
            except Exception as e:   # never let the server die
                log("Error:", repr(e))
                senden({"jsonrpc": "2.0", "id": msg.get("id"), "error": {"code": -32603, "message": str(e)}})
    finally:
        bruecke.stoppen()


if __name__ == "__main__":
    main()
