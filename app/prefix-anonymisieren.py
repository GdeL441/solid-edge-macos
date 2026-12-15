#!/usr/bin/env python3
"""Removes personal data from the prefix copy that goes into the app or DMG.

Invocation (by build-dmg.sh, on the copy inside the bundle, never on the working prefix):
    python3 -I prefix-anonymisieren.py <prefix> <user-in-prefix> [<neutral-name>]

- Wine user profile drive_c/users/<user> -> drive_c/users/<neutral> (default "user"); the app launcher
  maps it to the respective macOS user on first launch.
- Registry: clear Solid Edge/Femap recent-file lists, remove entries with Mac paths pointing into the
  user's home directory (fonts from ~/Library/Fonts – Wine re-registers fonts on startup),
  neutralize installation source, replace username.
- Hostname/domain: delete values under ComputerName and Tcpip\\Parameters as well as the [Volatile Environment]
  section (LOGONSERVER, USERDOMAIN ...) – wineboot recreates them on every session start from the current
  Mac's hostname. Remaining occurrences in the registry are neutralized.
- Files: WebView2 profiles (history/cache), Gecko profile (wine_gecko, contains paths with the 8.3 short name
  of the user folder), Temp, Recent.
At the end, all files (text and binary, including UTF-16) as well as file and symlink names are scanned for
username, full name, hostname, domain, and short name. Exit code 1 on matches – build-dmg.sh then aborts.
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import unicodedata

prefix, alt = sys.argv[1], sys.argv[2]
neu = sys.argv[3] if len(sys.argv) > 3 else "user"
home_win = "Z:\\\\Users\\\\" + alt          # as written (with doubled backslashes) in the .reg files
home_unix = "/Users/" + alt

MRU_SEKTION = re.compile(r"^\[Software\\\\Siemens\\\\.*\\\\(MRU|MRUex|Recent File List)\]", re.I)
MRU_WERT = re.compile(r'^"(File|Item)\d+"=')
QUELLE = re.compile(r'^"(InstallSource|LastUsedSource)"=')
# Hostname/domain: section -> values to delete (wineboot rewrites them on startup).
RECHNER_WERTE = [
    (re.compile(r"^\[System\\\\(ControlSet\d+|CurrentControlSet)\\\\Control\\\\ComputerName\\\\"
                r"(Active)?ComputerName\]", re.I), {"computername"}),
    (re.compile(r"^\[System\\\\(ControlSet\d+|CurrentControlSet)\\\\Services\\\\Tcpip6?\\\\Parameters"
                r"(\\\\Interfaces\\\\[^\]]*)?\]", re.I),
     {"hostname", "domain", "nv hostname", "nv domain", "dhcpdomain", "dhcpnameserver", "nameserver"}),
]
VOLATILE = re.compile(r"^\[Volatile Environment(\\\\[^\]]*)?\]", re.I)
WERTNAME = re.compile(r'^"((?:[^"\\]|\\.)*)"=')
# Domains that reveal nothing about the machine (and would only cause false positives when searched).
ALLGEMEINE_DOMAINS = {"local", "lan", "home", "localdomain", "domain", "box", "intern", "internal", "home.arpa"}


def rechnernamen():
    """Names of this Mac that could end up in the prefix: (hostnames, domains)."""
    roh = []
    for befehl in (["scutil", "--get", "ComputerName"], ["scutil", "--get", "LocalHostName"],
                   ["scutil", "--get", "HostName"], ["hostname"]):
        try:
            r = subprocess.run(befehl, capture_output=True, text=True, timeout=10)
            if r.returncode == 0:
                roh.append(r.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            pass
    roh.append(socket.gethostname())
    hosts, domains = set(), set()
    for n in filter(None, roh):
        hosts.add(n)
        hosts.add(n.replace(" ", "-"))               # LocalHostName spelling of the computer name
        kurz, _, domain = n.partition(".")
        hosts.add(kurz)
        hosts.add(kurz[:15])                          # NetBIOS name, as Wine sets it for COMPUTERNAME
        if domain and domain.lower() not in ALLGEMEINE_DOMAINS:
            domains.add(domain)
    hosts = {h for h in hosts if len(h) >= 4 and h.lower() not in ("localhost", "wine")}
    return sorted(hosts, key=len, reverse=True), sorted(domains, key=len, reverse=True)


def kurznamen(name):
    """Prefixes of 8.3 short names for a long folder name: Wine "ABCD~5QE", Windows "ABCDEF~1"."""
    if len(name) <= 8 and "." not in name and " " not in name:
        return []
    gross = re.sub(r'[^A-Z0-9!#$%&\'()@^_`{}-]', "_", name.upper())
    return sorted({gross[:4] + "~", gross[:6] + "~"}, key=len, reverse=True)


def vollname():
    """Full name of the macOS user (only for the residual scan), including ASCII-transliterated form."""
    try:
        n = subprocess.run(["id", "-F"], capture_output=True, text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return []
    ascii_n = unicodedata.normalize("NFKD", n).encode("ascii", "ignore").decode()
    return sorted({x for x in (n, unicodedata.normalize("NFD", n), ascii_n) if len(x) >= 4})


HOSTS, DOMAINS = rechnernamen()
KURZ = kurznamen(alt) if alt != neu else []


def neutralisieren(text):
    """Replace remaining occurrences of hostname, domain, and short name in registry text."""
    for k in KURZ:                                   # C:\users\ABCD~5QE\... -> C:\users\user\...
        text = re.sub(re.escape(k) + r"[~A-Z0-9_]*", neu, text, flags=re.I)
    for h in HOSTS:
        for d in DOMAINS:
            text = re.sub(re.escape(h + "." + d), "localhost", text, flags=re.I)
        text = re.sub(re.escape(h), "WINE", text, flags=re.I)
    for d in DOMAINS:
        text = re.sub(re.escape(d), "localdomain", text, flags=re.I)
    return text


for name in ("system.reg", "user.reg", "userdef.reg"):
    pfad = os.path.join(prefix, name)
    if not os.path.exists(pfad):
        continue
    zeilen = open(pfad, encoding="utf-8", errors="surrogateescape").read().split("\n")
    aus, in_mru, rechner, in_volatile, entfernt = [], False, set(), False, 0
    for z in zeilen:
        if z.startswith("["):
            in_mru = bool(MRU_SEKTION.match(z))
            in_volatile = bool(VOLATILE.match(z))
            rechner = next((w for s, w in RECHNER_WERTE if s.match(z)), set())
            if in_volatile:
                entfernt += 1
        if in_volatile:                 # drop entire section including header
            continue
        einzeilig = z.startswith('"') and not z.endswith("\\")
        if einzeilig and in_mru and MRU_WERT.match(z):
            entfernt += 1
            continue
        if einzeilig and rechner and (m := WERTNAME.match(z)) and m.group(1).lower() in rechner:
            entfernt += 1
            continue
        im_home = home_win.lower() in z.lower() or home_unix.lower() in z.lower()
        if einzeilig and QUELLE.match(z) and im_home:
            z = re.sub(r'=(str\(2\):)?".*"', r'="C:\\\\installer\\\\"', z)
        elif einzeilig and z.startswith('"PackageName"=') and im_home:
            z = re.sub(r'=".*[/\\]([^/\\"]+)"$', r'="\1"', z)      # keep only the MSI filename
        elif einzeilig and im_home:
            entfernt += 1               # fonts from ~/Library/Fonts, paths into project folder, etc.
            continue
        aus.append(z)
    text = "\n".join(aus)
    text = re.sub(re.escape(alt), neu, text, flags=re.I)
    text = neutralisieren(text)
    open(pfad, "w", encoding="utf-8", errors="surrogateescape").write(text)
    print(f"{name}: {entfernt} entries removed")

users = os.path.join(prefix, "drive_c", "users")
if os.path.isdir(os.path.join(users, alt)) and alt != neu:
    shutil.rmtree(os.path.join(users, neu), ignore_errors=True)
    os.rename(os.path.join(users, alt), os.path.join(users, neu))
profil = os.path.join(users, neu)

for rel in ("AppData/Local/Temp", "AppData/Roaming/Microsoft/Windows/Recent", "Temp",
            "AppData/Local/Siemens/San",                                   # usage statistics
            "AppData/Local/CrashDumps/Luxion",                             # KeyShot crash dumps
            "AppData/Roaming/Siemens/Solid Edge/Version 226/Log Files"):
    d = os.path.join(profil, rel)
    if os.path.isdir(d):
        for e in os.listdir(d):
            p = os.path.join(d, e)
            shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.remove(p)

# WebView2 user data (history, cookies, cache) lives in the user profile, e.g.
# AppData/Roaming/Siemens/Solid Edge/Version 226/EBWebView. Do NOT search under Program Files: part of the
# WebView2 runtime there is also named "EBWebView" (EmbeddedBrowserWebView.dll) – without it the start page won't load.
# Likewise the Gecko profile (AppData/Roaming/wine_gecko: secmod.db etc. with paths using the short name of the
# user folder) – Wine recreates it when needed. The Gecko runtime itself is under windows/system32/gecko.
for wurzel, ordner, _ in os.walk(users):
    for o in list(ordner):
        if o in ("EBWebView", "wine_gecko"):
            shutil.rmtree(os.path.join(wurzel, o), ignore_errors=True)
            ordner.remove(o)

# Neutralize username/hostname paths in KeyShot KSSettings.xml if present under Public or user Documents.
for ks_root in (os.path.join(users, "Public", "Documents"), os.path.join(profil, "Documents")):
    if not os.path.isdir(ks_root):
        continue
    for ks_sub in ("KeyShot Studio", "KeyShot"):
        ks_xml = os.path.join(ks_root, ks_sub, "KSSettings.xml")
        if os.path.isfile(ks_xml):
            xml_text = open(ks_xml, encoding="utf-8", errors="surrogateescape").read()
            xml_text = re.sub(re.escape(alt), neu, xml_text, flags=re.I)
            xml_text = neutralisieren(xml_text)
            open(ks_xml, "w", encoding="utf-8", errors="surrogateescape").write(xml_text)

# --- Residual scan: all files (text and binary, UTF-8/ASCII and UTF-16) plus file and symlink names -----------
begriffe = ([alt] if alt != neu else []) + HOSTS + DOMAINS + KURZ + vollname()
if not begriffe:
    sys.exit("No search terms determined for the residual scan.")
# Terms that contain another term will already be found by searching for the shorter one (e.g. "host.home.lan").
begriffe = [b for b in dict.fromkeys(begriffe)
            if not any(a != b and a.lower() in b.lower() for a in begriffe)]
# Fast alternative to regexes: lowercase each block once (bytes.lower only affects ASCII), then search per pattern.
# UTF-16 LE without the trailing null byte also matches UTF-16 BE (where the null precedes each character).
MUSTER = []
for b in begriffe:
    MUSTER.append((b.encode("utf-8").lower(), b))
    MUSTER.append((b.encode("utf-16-le")[:-1].lower(), b + " (UTF-16)"))
SUCHE_TEXT = re.compile("|".join(re.escape(b) for b in begriffe), re.I)
UEBERLAPPUNG = max(len(m) for m, _ in MUSTER)


def datei_treffer(pfad):
    gefunden = set()
    with open(pfad, "rb") as f:
        rest = b""
        while block := f.read(1 << 24):
            daten = (rest + block).lower()
            gefunden.update(name for m, name in MUSTER if m in daten)
            rest = daten[-UEBERLAPPUNG:]
    return gefunden


print("Searching for:", ", ".join(repr(b) for b in begriffe), flush=True)
rest = []
for wurzel, ordner, dateien in os.walk(prefix):
    for n in ordner + dateien:
        p = os.path.join(wurzel, n)
        rel = os.path.relpath(p, prefix)
        if m := SUCHE_TEXT.search(rel):
            rest.append((rel, "name", {m.group()}))
        if os.path.islink(p):
            if m := SUCHE_TEXT.search(os.readlink(p)):
                rest.append((rel, "symlink target", {m.group()}))
            continue
        if n in dateien and os.path.isfile(p):
            # Skip content scanning of Siemens's and KeyShot's read-only program files (OSS credits like "Gilles Vollant"
            # in zlib.dll / quazip.dll / zlib_ks.dll / ReadMe_OSS.htm) and Wine Gecko's built-in spellcheck dictionaries.
            if (rel.startswith("drive_c/Program Files/Siemens/") or
                rel.startswith("drive_c/Program Files/KeyShot Studio/") or
                rel.startswith("drive_c/windows/system32/gecko/") or
                rel.startswith("drive_c/windows/syswow64/gecko/")):
                continue
            try:
                if t := datei_treffer(p):
                    rest.append((rel, "content", t))
            except OSError as e:
                print(f"Warning: {rel} not readable ({e})", file=sys.stderr)

if rest:
    print(f"\nERROR: {len(rest)} residual occurrences of personal data in prefix:", file=sys.stderr)
    for rel, wo, t in rest[:50]:
        print(f"  {rel} ({wo}): {', '.join(sorted(t))}", file=sys.stderr)
    if len(rest) > 50:
        print(f"  ... and {len(rest) - 50} more", file=sys.stderr)
    sys.exit(1)
print("Residual occurrences: none")
