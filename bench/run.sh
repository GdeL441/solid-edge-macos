#!/usr/bin/env bash
# Automated benchmark runner for Solid Edge 2026 on macOS.
# Usage: ./bench/run.sh [label] [notes]
# Environment overrides (e.g. SE_GL_BACKEND=winemetalgl SE_RETINA_VIEWPORT=1) are respected.
set -euo pipefail

HIER="$(cd "$(dirname "$0")" && pwd)"
SE_ROOT="$(cd "$HIER/.." && pwd)"
export SE_ROOT
cd "$SE_ROOT"

LABEL="${1:-run}"
NOTES="${2:-}"

source "$SE_ROOT/env.sh"

TEIL="${SE_TESTDATEI:-C:\\Program Files\\Siemens\\Solid Edge 2026\\Training\\block.par}"
if [ ! -f "$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Training/block.par" ]; then
  TEIL="C:\\Program Files\\Siemens\\Solid Edge 2026\\Template\\$SE_STANDARD\\$(echo "$SE_STANDARD" | tr '[:upper:]' '[:lower:]') part.par"
fi

STAMP="$(date +%Y%m%d-%H%M%S)"
LOG="$SE_LOGS/bench-$STAMP.log"
OUT_JSON="$SE_LOGS/bench-$STAMP.json"

# Ensure clean shutdown before applying config / launching
"$WINESERVER" -k >/dev/null 2>&1 || true
sleep 1

if [ "${SE_BENCH_SKIP_APPLY:-0}" != "1" ] && [ -x "$SE_ROOT/apply-config.sh" ]; then
  "$SE_ROOT/apply-config.sh"
fi

# Pre-compile sebridge.exe before launching Edge.exe so csc.exe never races with startup
python3 -c 'import os, sys; sys.path.insert(0, os.path.join(sys.argv[1], "mcp")); import solidedge_mcp as m; m.bruecke.uebersetzen()' "$SE_ROOT"

export MEMDC_GL_PERF=1
export WINEDEBUG="${WINEDEBUG:--all}"

echo "==> Starting Solid Edge ($LABEL): backend=$SE_GL_BACKEND retina_ui=$SE_RETINA_UI retina_vp=$SE_RETINA_VIEWPORT dpi=$SE_DPI"
echo "    File: $TEIL"
echo "    Log:  $LOG"

( cd "$(dirname "$SE_EXE")" && nohup "$WINE" "$SE_EXE" "$TEIL" </dev/null >"$LOG" 2>&1 & ) </dev/null >/dev/null 2>&1

cleanup() {
  "$WINESERVER" -k >/dev/null 2>&1 || true
}
trap cleanup EXIT

# Wait for Edge.exe to open the document and respond to COM bridge
python3 - "$SE_ROOT" "$OUT_JSON" <<'PY'
import json, os, sys, time

se_root = sys.argv[1]
out_json = sys.argv[2]
sys.path.insert(0, os.path.join(se_root, "mcp"))
import solidedge_mcp as m

deadline = time.time() + 120
ready = False
last_err = None
while time.time() < deadline:
    if not m.solid_edge_laeuft():
        time.sleep(1)
        continue
    try:
        st = m.bruecke.aufruf("status", {}, timeout=15)
        if st and len(st.get("dokumente") or []) >= 1:
            ready = True
            break
    except Exception as e:
        last_err = str(e)
    time.sleep(2)

if not ready:
    print(f"ERROR: Solid Edge did not become ready within 120s (last_err={last_err})", file=sys.stderr)
    sys.exit(1)

print("    Solid Edge ready, settling for 15s ...", flush=True)
time.sleep(15)

# Warm-up rotation
m.bruecke.aufruf("bench", {"n": 6, "winkel": 10}, timeout=120)

# 3 benchmark runs of 36 x 10 deg rotations
runs = []
t_start = time.time()
for i in range(3):
    r = m.bruecke.aufruf("bench", {"n": 36, "winkel": 10}, timeout=180)
    runs.append(r)
    print(f"    bench #{i+1}: median={r['median_ms']} ms, p95={r['p95_ms']} ms, mean={r['mean_ms']} ms, max={r['max_ms']} ms", flush=True)

# Ribbon / UI responsiveness test: switch standard views via StartCommand (32810=iso, 32811=front, 32813=top) + DoIdle
cmd_times = []
for cid in (32810, 32811, 32813, 32812, 32810):
    t0 = time.perf_counter()
    m.bruecke.aufruf("befehl", {"name": str(cid)}, timeout=30)
    cmd_times.append((time.perf_counter() - t0) * 1000.0)
cmd_times.sort()
cmd_med = round(cmd_times[len(cmd_times) // 2], 2)
print(f"    command round-trip median: {cmd_med} ms", flush=True)

# Attempt graceful quit timing (close unsaved doc first so no Save prompt blocks Quit)
quit_t0 = time.time()
try:
    m.bruecke.aufruf("schliessen", {"speichern": False}, timeout=15)
except Exception:
    pass
try:
    m.bruecke.aufruf("com", {"pfad": "Quit()"}, timeout=10)
except Exception:
    pass
m.bruecke.stoppen()
for _ in range(20):
    if not m.solid_edge_laeuft():
        break
    time.sleep(0.5)
quit_s = round(time.time() - quit_t0, 2)
exited_cleanly = not m.solid_edge_laeuft()
print(f"    clean quit: {exited_cleanly} ({quit_s}s)", flush=True)

meds = sorted(r["median_ms"] for r in runs)
p95s = sorted(r["p95_ms"] for r in runs)
res = {
    "runs": runs,
    "median_of_medians_ms": meds[1],
    "median_of_p95_ms": p95s[1],
    "cmd_median_ms": cmd_med,
    "exited_cleanly": exited_cleanly,
    "quit_s": quit_s,
}
with open(out_json, "w") as f:
    json.dump(res, f, indent=2)
PY

# Parse memdc_gl perf lines and append to docs/performance-log.md
python3 - "$SE_ROOT" "$LOG" "$OUT_JSON" "$LABEL" "$NOTES" <<'PY'
import json, os, re, statistics, subprocess, sys, time

se_root, log_path, json_path, label, notes = sys.argv[1:6]
res = json.load(open(json_path))

pat = re.compile(
    r"memdc_gl perf: \[\d+\] StretchDIBits=(\d+) \(([0-9.]+) MB, ([0-9.]+) ms(?:, dup_skip=(\d+))?\) "
    r"copy_back=(\d+/\d+/\d+/\d+/\d+) \(([0-9.]+) ms\) "
    r"swap_win=(\d+) swap_mem=(\d+) wmgl_front_swap=(\d+) flush=(\d+) finish=(\d+)"
)
active_stretch = []
active_mb = []
active_stretch_ms = []
active_dup_skip = []
active_cb = []
active_cb_ms = []
active_wmgl_swaps = []

for line in open(log_path, errors="replace"):
    m = pat.search(line)
    if not m:
        continue
    sc = int(m.group(1))
    mb = float(m.group(2))
    sms = float(m.group(3))
    ds = int(m.group(4) or 0)
    cb_parts = [int(x) for x in m.group(5).split("/")]
    cb_tot = sum(cb_parts)
    cb_ms = float(m.group(6))
    sw = int(m.group(7))
    wfs = int(m.group(9))
    if sc > 0 or sw > 0 or wfs > 0 or ds > 0:
        active_stretch.append(sc)
        active_mb.append(mb)
        active_stretch_ms.append(sms)
        active_dup_skip.append(ds)
        active_cb.append(cb_tot)
        active_cb_ms.append(cb_ms)
        active_wmgl_swaps.append(wfs)

def avg(xs):
    return round(statistics.mean(xs), 1) if xs else 0.0

def peak(xs):
    return round(max(xs), 1) if xs else 0.0

git_rev = subprocess.check_output(["git", "-C", se_root, "rev-parse", "--short", "HEAD"], text=True).strip()
cfg = f"gl={os.environ.get('SE_GL_BACKEND','?')}, r_ui={os.environ.get('SE_RETINA_UI','?')}, r_vp={os.environ.get('SE_RETINA_VIEWPORT','?')}, dpi={os.environ.get('SE_DPI','?')}"
if notes:
    cfg_notes = notes
else:
    cfg_notes = f"quit={res['exited_cleanly']}({res['quit_s']}s), wmgl_fswap_peak={peak(active_wmgl_swaps)}, dup_skip_tot={sum(active_dup_skip)}"

row = (
    f"| {time.strftime('%Y-%m-%d %H:%M')} `{git_rev}` "
    f"| {label} "
    f"| `{cfg}` "
    f"| **{res['median_of_medians_ms']}** "
    f"| {res['median_of_p95_ms']} "
    f"| avg {avg(active_stretch)} / peak {peak(active_stretch)} "
    f"| avg {avg(active_mb)} / peak {peak(active_mb)} "
    f"| avg {avg(active_stretch_ms)} / peak {peak(active_stretch_ms)} "
    f"| avg {avg(active_cb)} ({avg(active_cb_ms)} ms) "
    f"| cmd {res['cmd_median_ms']} ms "
    f"| {cfg_notes} |\n"
)

log_md = os.path.join(se_root, "docs", "performance-log.md")
with open(log_md, "a") as f:
    f.write(row)
print("Appended to docs/performance-log.md:")
print(row.strip())
PY
