#!/usr/bin/env python3
"""Removes personal data from the prefix copy that goes into the app bundle or DMG.

Usage (called by build-dmg.sh on the staged copy, never on the working prefix):
    python3 -I anonymize-prefix.py <prefix> <user-in-prefix> [<neutral-name>]

- Wine user profile drive_c/users/<user> -> drive_c/users/<neutral> (default "user").
- Registry: clears Solid Edge/Femap recent-file lists, removes entries referencing the user's Mac home
  folder, neutralizes installation source paths, and replaces username occurrences.
- Hostname/domain: removes values under ComputerName and Tcpip\\Parameters plus [Volatile Environment]
  (wineboot recreates them from the current Mac's hostname). Remaining occurrences are neutralized.
- Files: removes WebView2 profiles, Gecko profiles, Temp, Recent, usage stats, and KeyShot crash dumps.
Finally scans all non-vendor files (text, binary, UTF-16) and file/symlink names for residual matches;
exits 1 if any are found so build-dmg.sh aborts.
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import unicodedata

prefix, old_user = sys.argv[1], sys.argv[2]
new_user = sys.argv[3] if len(sys.argv) > 3 else "user"
home_win = "Z:\\\\Users\\\\" + old_user
home_unix = "/Users/" + old_user

MRU_SECTION = re.compile(r"^\[Software\\\\Siemens\\\\.*\\\\(MRU|MRUex|Recent File List)\]", re.I)
MRU_VALUE = re.compile(r'^"(File|Item)\d+"=')
SOURCE_VALUE = re.compile(r'^"(InstallSource|LastUsedSource)"=')
HOST_VALUES = [
    (re.compile(r"^\[System\\\\(ControlSet\d+|CurrentControlSet)\\\\Control\\\\ComputerName\\\\"
                r"(Active)?ComputerName\]", re.I), {"computername"}),
    (re.compile(r"^\[System\\\\(ControlSet\d+|CurrentControlSet)\\\\Services\\\\Tcpip6?\\\\Parameters"
                r"(\\\\Interfaces\\\\[^\]]*)?\]", re.I),
     {"hostname", "domain", "nv hostname", "nv domain", "dhcpdomain", "dhcpnameserver", "nameserver"}),
]
VOLATILE_SECTION = re.compile(r"^\[Volatile Environment(\\\\[^\]]*)?\]", re.I)
IDENTITY_VALUES = [
    (re.compile(r"^\[Software\\\\Siemens\\\\Solid Edge(\\\\Version \d+\\\\CurrentVersion)?\]", re.I),
     {"owner", "company"}),
    (re.compile(r"^\[Software\\\\(Wow6432Node\\\\)?Microsoft\\\\Windows( NT)?\\\\CurrentVersion\]", re.I),
     {"registeredowner", "registeredorganization"}),
    (re.compile(r"^\[Software\\\\Siemens\\\\Solid Edge\\\\Version \d+\\\\PrefSets\\\\Options-UserInfo\]", re.I),
     {"name", "initials", "address"}),
]
GENERIC_IDENTITY = {"user", "siemens", "solid edge", "microsoft", "apple", "localhost", "wine"}
VALUE_NAME = re.compile(r'^"((?:[^"\\]|\\.)*)"=')
STRING_VALUE = re.compile(r'^"((?:[^"\\]|\\.)*)"="((?:[^"\\]|\\.)*)"\s*$')
GENERIC_DOMAINS = {"local", "lan", "home", "localdomain", "domain", "box", "intern", "internal", "home.arpa"}


def host_names():
    raw = []
    for cmd in (["scutil", "--get", "ComputerName"], ["scutil", "--get", "LocalHostName"],
                ["scutil", "--get", "HostName"], ["hostname"]):
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=10)
            if r.returncode == 0:
                raw.append(r.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            pass
    raw.append(socket.gethostname())
    hosts, domains = set(), set()
    for n in filter(None, raw):
        hosts.add(n)
        hosts.add(n.replace(" ", "-"))
        short, _, domain = n.partition(".")
        hosts.add(short)
        hosts.add(short[:15])
        if domain and domain.lower() not in GENERIC_DOMAINS:
            domains.add(domain)
    hosts = {h for h in hosts if len(h) >= 4 and h.lower() not in ("localhost", "wine")}
    return sorted(hosts, key=len, reverse=True), sorted(domains, key=len, reverse=True)


def short_names(name):
    if len(name) <= 8 and "." not in name and " " not in name:
        return []
    upper = re.sub(r'[^A-Z0-9!#$%&\'()@^_`{}-]', "_", name.upper())
    return sorted({upper[:4] + "~", upper[:6] + "~"}, key=len, reverse=True)


def full_name():
    try:
        n = subprocess.run(["id", "-F"], capture_output=True, text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return []
    ascii_n = unicodedata.normalize("NFKD", n).encode("ascii", "ignore").decode()
    return sorted({x for x in (n, unicodedata.normalize("NFD", n), ascii_n) if len(x) >= 4})


HOSTS, DOMAINS = host_names()
SHORT = short_names(old_user) if old_user != new_user else []


def replace_user(text, is_reg=False):
    if old_user == new_user:
        return text
    u = re.escape(old_user)
    text = re.sub(
        rf'(?i)((?:\\+|/)users(?:\\+|/)){u}(?=$|[/\\"\s;,:<>])',
        lambda m: m.group(1) + new_user,
        text,
    )
    if len(old_user) >= 5:
        text = re.sub(rf'(?i)(?<![A-Za-z0-9_]){u}(?![A-Za-z0-9_])', new_user, text)
    elif is_reg:
        text = re.sub(
            rf'(?im)^("(?:user|username|logname|defaultusername|owner|registeredowner|author)"="){u}(")\s*$',
            lambda m: m.group(1) + new_user + m.group(2),
            text,
        )
    return text


def neutralize(text):
    for s in SHORT:
        text = re.sub(re.escape(s) + r"[~A-Z0-9_]*", new_user, text, flags=re.I)
    for h in HOSTS:
        for d in DOMAINS:
            text = re.sub(re.escape(h + "." + d), "localhost", text, flags=re.I)
        text = re.sub(re.escape(h), "WINE", text, flags=re.I)
    for d in DOMAINS:
        text = re.sub(re.escape(d), "localdomain", text, flags=re.I)
    return text


extra_identity_terms = []
for env_key in ("SE_USER_NAME", "SE_ORGANIZATION"):
    env_val = os.environ.get(env_key, "").strip()
    if len(env_val) >= 4 and env_val.lower() not in GENERIC_IDENTITY:
        extra_identity_terms.append(env_val)

for name in ("system.reg", "user.reg", "userdef.reg"):
    path = os.path.join(prefix, name)
    if not os.path.exists(path):
        continue
    lines = open(path, encoding="utf-8", errors="surrogateescape").read().split("\n")
    out, in_mru, host_keys, id_keys, in_volatile, removed = [], False, set(), set(), False, 0
    for line in lines:
        if line.startswith("["):
            in_mru = bool(MRU_SECTION.match(line))
            in_volatile = bool(VOLATILE_SECTION.match(line))
            host_keys = next((keys for pat, keys in HOST_VALUES if pat.match(line)), set())
            id_keys = next((keys for pat, keys in IDENTITY_VALUES if pat.match(line)), set())
            if in_volatile:
                removed += 1
        if in_volatile:
            continue
        single_line = line.startswith('"') and not line.endswith("\\")
        if single_line and in_mru and MRU_VALUE.match(line):
            removed += 1
            continue
        if single_line and host_keys and (m := VALUE_NAME.match(line)) and m.group(1).lower() in host_keys:
            removed += 1
            continue
        if single_line and id_keys and (m := STRING_VALUE.match(line)) and m.group(1).lower() in id_keys:
            old_val = m.group(2).replace('\\\\', '\\').replace('\\"', '"').strip()
            if old_val:
                if len(old_val) >= 4 and old_val.lower() not in GENERIC_IDENTITY:
                    extra_identity_terms.append(old_val)
                line = f'"{m.group(1)}"=""'
                removed += 1
            out.append(line)
            continue
        in_home = home_win.lower() in line.lower() or home_unix.lower() in line.lower()
        if single_line and SOURCE_VALUE.match(line) and in_home:
            line = re.sub(r'=(str\(2\):)?".*"', r'="C:\\\\installer\\\\"', line)
        elif single_line and line.startswith('"PackageName"=') and in_home:
            line = re.sub(r'=".*[/\\]([^/\\"]+)"$', r'="\1"', line)
        elif single_line and in_home:
            removed += 1
            continue
        out.append(line)
    text = "\n".join(out)
    text = replace_user(text, is_reg=True)
    text = re.sub(
        r'(?i)(C:\\\\users\\\\)(?!Public(?:\\\\|"|$)|Default(?:\\\\|"|$)|All Users(?:\\\\|"|$))[^"\\\\]+',
        lambda m: m.group(1) + new_user,
        text,
    )
    text = neutralize(text)
    open(path, "w", encoding="utf-8", errors="surrogateescape").write(text)
    print(f"{name}: {removed} entries removed")

users = os.path.join(prefix, "drive_c", "users")
if os.path.isdir(users):
    for entry in os.listdir(users):
        ep = os.path.join(users, entry)
        if os.path.islink(ep):
            os.remove(ep)
if os.path.isdir(os.path.join(users, old_user)) and old_user != new_user:
    shutil.rmtree(os.path.join(users, new_user), ignore_errors=True)
    os.rename(os.path.join(users, old_user), os.path.join(users, new_user))
profile = os.path.join(users, new_user)

for rel in ("AppData/Local/Temp", "AppData/Roaming/Microsoft/Windows/Recent", "Temp",
            "AppData/Local/Siemens/San",
            "AppData/Local/Siemens/Splm",
            "AppData/Local/CrashDumps/Luxion",
            "AppData/Roaming/Siemens/Solid Edge/Version 226/Log Files",
            "AppData/Roaming/Siemens/Solid Edge/Version 226/Open Documents"):
    d = os.path.join(profile, rel)
    if os.path.isdir(d):
        for e in os.listdir(d):
            p = os.path.join(d, e)
            shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.remove(p)

for rel_file in ("AppData/Roaming/Siemens/Solid Edge/Version 226/KeyshotProcesses.txt",):
    fp = os.path.join(profile, rel_file)
    if os.path.isfile(fp) or os.path.islink(fp):
        os.remove(fp)

# Remove WebView2/Gecko user profiles under users/ only (do not touch Program Files or system32/gecko).
for root_dir, dirs, _ in os.walk(users):
    for d in list(dirs):
        if d in ("EBWebView", "wine_gecko"):
            shutil.rmtree(os.path.join(root_dir, d), ignore_errors=True)
            dirs.remove(d)

for ks_root in (os.path.join(users, "Public", "Documents"), os.path.join(profile, "Documents")):
    if not os.path.isdir(ks_root):
        continue
    for ks_sub in ("KeyShot Studio", "KeyShot"):
        ks_xml = os.path.join(ks_root, ks_sub, "KSSettings.xml")
        if os.path.isfile(ks_xml):
            xml_text = open(ks_xml, encoding="utf-8", errors="surrogateescape").read()
            xml_text = replace_user(xml_text, is_reg=False)
            xml_text = neutralize(xml_text)
            open(ks_xml, "w", encoding="utf-8", errors="surrogateescape").write(xml_text)

short_user_scan = old_user != new_user and len(old_user) < 5
terms = ([old_user] if old_user != new_user and len(old_user) >= 5 else []) + HOSTS + DOMAINS + SHORT + full_name() + extra_identity_terms
if not terms and not short_user_scan:
    sys.exit("No search terms determined for the residual scan.")
terms = [t for t in dict.fromkeys(terms) if not any(a != t and a.lower() in t.lower() for a in terms)]
PATTERNS = []
for t in terms:
    PATTERNS.append((t.encode("utf-8").lower(), t))
    PATTERNS.append((t.encode("utf-16-le")[:-1].lower(), t + " (UTF-16)"))
TEXT_RE = re.compile("|".join(re.escape(t) for t in terms), re.I) if terms else None
SHORT_USER_NAME_RE = None
SHORT_USER_UTF8_RE = None
SHORT_USER_UTF16_RE = None
SHORT_USER_UTF8_NEEDLE = None
SHORT_USER_UTF16_NEEDLE = None
OVERLAP = max((len(m) for m, _ in PATTERNS), default=0)
if short_user_scan:
    u_utf8 = old_user.encode("utf-8").lower()
    u_utf16 = old_user.lower().encode("utf-16-le")
    SHORT_USER_NAME_RE = re.compile(rf'(?i)(?:^|[/\\])users[/\\]{re.escape(old_user)}(?:$|[/\\])')
    SHORT_USER_UTF8_NEEDLE = b"users"
    SHORT_USER_UTF16_NEEDLE = b"u\x00s\x00e\x00r\x00s\x00"
    SHORT_USER_UTF8_RE = re.compile(br'(?:\\+|/)users(?:\\+|/)' + re.escape(u_utf8) + br'(?![a-z0-9_])')
    SHORT_USER_UTF16_RE = re.compile(
        br'(?:(?:\\\x00)+|/\x00)u\x00s\x00e\x00r\x00s\x00(?:(?:\\\x00)+|/\x00)' + re.escape(u_utf16) + br'(?![a-z0-9_]\x00)'
    )
    OVERLAP = max(OVERLAP, 32 + len(u_utf16))


def file_hits(path):
    found = set()
    with open(path, "rb") as f:
        tail = b""
        while block := f.read(1 << 24):
            data = (tail + block).lower()
            found.update(name for pat, name in PATTERNS if pat in data)
            if short_user_scan:
                if SHORT_USER_UTF8_NEEDLE in data and SHORT_USER_UTF8_RE.search(data):
                    found.add(f"users/{old_user}")
                if SHORT_USER_UTF16_NEEDLE in data and SHORT_USER_UTF16_RE.search(data):
                    found.add(f"users/{old_user} (UTF-16)")
            tail = data[-OVERLAP:] if OVERLAP else b""
    return found


search_desc = [repr(t) for t in terms] + ([repr(f"users/{old_user}")] if short_user_scan else [])
print("Searching for:", ", ".join(search_desc), flush=True)
residuals = []
for root_dir, dirs, files in os.walk(prefix):
    for n in dirs + files:
        p = os.path.join(root_dir, n)
        rel = os.path.relpath(p, prefix)
        name_hits = set()
        if TEXT_RE and (m := TEXT_RE.search(rel)):
            name_hits.add(m.group())
        if SHORT_USER_NAME_RE and SHORT_USER_NAME_RE.search(rel):
            name_hits.add(f"users/{old_user}")
        if name_hits:
            residuals.append((rel, "name", name_hits))
        if os.path.islink(p):
            target = os.readlink(p)
            link_hits = set()
            if TEXT_RE and (m := TEXT_RE.search(target)):
                link_hits.add(m.group())
            if SHORT_USER_NAME_RE and SHORT_USER_NAME_RE.search(target):
                link_hits.add(f"users/{old_user}")
            if link_hits:
                residuals.append((rel, "symlink target", link_hits))
            continue
        if n in files and os.path.isfile(p):
            if (rel.startswith("drive_c/Program Files/Siemens/") or
                rel.startswith("drive_c/Program Files/KeyShot Studio/") or
                rel.startswith("drive_c/windows/system32/gecko/") or
                rel.startswith("drive_c/windows/syswow64/gecko/")):
                continue
            try:
                if hits := file_hits(p):
                    residuals.append((rel, "content", hits))
            except OSError as e:
                print(f"Warning: {rel} not readable ({e})", file=sys.stderr)

if residuals:
    print(f"\nERROR: {len(residuals)} residual occurrences of personal data in prefix:", file=sys.stderr)
    for rel, where, hits in residuals[:50]:
        print(f"  {rel} ({where}): {', '.join(sorted(hits))}", file=sys.stderr)
    if len(residuals) > 50:
        print(f"  ... and {len(residuals) - 50} more", file=sys.stderr)
    sys.exit(1)
print("Residual occurrences: none")
