#!/usr/bin/env bash
# Automated benchmark runner for Solid Edge 2026 on macOS (MetalSharp Wine 17.0).
# Usage: ./bench/run.sh [label] [notes]
# Environment overrides (e.g. SE_RETINA_VIEWPORT=0 SE_TEST_FILE=...) are respected.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SE_ROOT="$(cd "$HERE/.." && pwd)"
export SE_ROOT
cd "$SE_ROOT"

LABEL="${1:-run}"
NOTES="${2:-}"

source "$SE_ROOT/env.sh"

if [ -n "${SE_TEST_FILE:-}" ]; then
  TEST_PART="$SE_TEST_FILE"
elif [ -f "$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Training/block.par" ]; then
  TEST_PART='C:\Program Files\Siemens\Solid Edge 2026\Training\block.par'
else
  TEST_PART="C:\\Program Files\\Siemens\\Solid Edge 2026\\Template\\$SE_STANDARD\\$(echo "$SE_STANDARD" | tr '[:upper:]' '[:lower:]') part.par"
fi

STAMP="$(date +%Y%m%d-%H%M%S)"
LOG="$SE_LOGS/bench-$STAMP.log"
OUT_JSON="$SE_LOGS/bench-$STAMP.json"

if pgrep -qf 'Program[/\\]Edge\.exe'; then
  echo "Solid Edge is running - save your work and close it first." >&2
  exit 1
fi
"$WINESERVER" -k >/dev/null 2>&1 || true
sleep 1

if [ "${SE_BENCH_SKIP_APPLY:-0}" != "1" ] && [ -x "$SE_ROOT/apply-config.sh" ]; then
  "$SE_ROOT/apply-config.sh"
fi

# Pre-compile sebridge.exe before launching Edge.exe so csc.exe never races with startup.
python3 -c 'import os, sys; sys.path.insert(0, os.path.join(sys.argv[1], "mcp")); import solidedge_mcp as m; m.bridge.compile()' "$SE_ROOT"

export MEMDC_GL_PERF=1
export WINEDEBUG="${WINEDEBUG:--all}"

echo "==> Starting Solid Edge ($LABEL): runtime=ms17 msync=$SE_MSYNC_STATUS retina_ui=$SE_RETINA_UI retina_vp=$SE_RETINA_VIEWPORT dpi=$SE_DPI"
echo "    File: $TEST_PART"
echo "    Log:  $LOG"

( cd "$(dirname "$SE_EXE")" && nohup "$WINE" "$SE_EXE" "$TEST_PART" </dev/null >"$LOG" 2>&1 & ) </dev/null >/dev/null 2>&1

cleanup() {
  "$WINESERVER" -k >/dev/null 2>&1 || true
}
trap cleanup EXIT

python3 - "$SE_ROOT" "$OUT_JSON" <<'PY'
import json, os, statistics, subprocess, sys, time

se_root = sys.argv[1]
out_json = sys.argv[2]
sys.path.insert(0, os.path.join(se_root, "mcp"))
import solidedge_mcp as m

def sample_edge_rss_mb():
    try:
        p = subprocess.run(["pgrep", "-f", r"Program[/\\]Edge\.exe"], capture_output=True, text=True)
        pids = [x.strip() for x in p.stdout.splitlines() if x.strip().isdigit()]
        if not pids:
            return None
        ps = subprocess.run(["ps", "-o", "rss=", "-p", ",".join(pids)], capture_output=True, text=True)
        kb = sum(int(x.strip()) for x in ps.stdout.splitlines() if x.strip().isdigit())
        return round(kb / 1024.0, 1)
    except Exception:
        return None

deadline = time.time() + 120
ready = False
last_err = None
stable_count = 0
last_sig = None
poll_delay = 1.0
while time.time() < deadline:
    if not m.solid_edge_running():
        stable_count = 0
        last_sig = None
        time.sleep(min(poll_delay, max(0.1, deadline - time.time())))
        poll_delay = min(2.0, poll_delay * 1.25)
        continue
    try:
        st = m.bridge.call("status", {}, timeout=15)
        docs = (st or {}).get("documents") or []
        if len(docs) >= 1:
            sig = (st.get("activeDocument"), tuple(sorted(d.get("name") or "" for d in docs)))
            if sig == last_sig:
                stable_count += 1
            else:
                stable_count = 1
                last_sig = sig
            if stable_count >= 2:
                ready = True
                break
            time.sleep(0.5)
            continue
        stable_count = 0
        last_sig = None
    except Exception as e:
        last_err = str(e)
        stable_count = 0
        last_sig = None
        if not m.bridge.running():
            m.bridge.stop()
    time.sleep(min(poll_delay, max(0.1, deadline - time.time())))
    poll_delay = min(2.0, poll_delay * 1.25)

if not ready:
    print(f"ERROR: Solid Edge did not become ready within 120s (last_err={last_err})", file=sys.stderr)
    sys.exit(1)

min_settle = float(os.environ.get("SE_BENCH_MIN_SETTLE_S", "2"))
if min_settle > 0:
    print(f"    Solid Edge stable (2x), settling {min_settle:g}s before adaptive warm-up ...", flush=True)
    time.sleep(min_settle)

warm_meds = []
for w_i in range(5):
    wr = m.bridge.call("bench", {"n": 12, "angle": 10}, timeout=120)
    warm_meds.append(wr["median_ms"])
    if len(warm_meds) >= 2:
        prev, cur = warm_meds[-2], warm_meds[-1]
        if abs(cur - prev) / max(prev, 1e-6) <= 0.10:
            break
print(f"    warm-up converged after {len(warm_meds)} round(s): {warm_meds}", flush=True)

var_thresh = float(os.environ.get("SE_BENCH_VARIANCE_THRESHOLD", "0.08"))
runs = []
spread = 0.0
for i in range(5):
    r = m.bridge.call("bench", {"n": 36, "angle": 10}, timeout=180)
    runs.append(r)
    print(f"    bench #{i+1}: median={r['median_ms']} ms, p95={r['p95_ms']} ms, mean={r['mean_ms']} ms, max={r['max_ms']} ms", flush=True)
    if len(runs) >= 3:
        meds_cur = [x["median_ms"] for x in runs]
        mid = max(statistics.median(meds_cur), 1e-6)
        spread = (max(meds_cur) - min(meds_cur)) / mid
        if spread <= var_thresh:
            break

ping_times = []
for _ in range(5):
    t0 = time.perf_counter()
    m.bridge.call("ping", {}, timeout=15)
    ping_times.append((time.perf_counter() - t0) * 1000.0)
ping_times.sort()
ping_med = round(ping_times[len(ping_times) // 2], 2)

cmd_times = []
for cid in (32810, 32811, 32813, 32812, 32810):
    t0 = time.perf_counter()
    m.bridge.call("command", {"name": str(cid)}, timeout=30)
    cmd_times.append((time.perf_counter() - t0) * 1000.0)
cmd_times.sort()
cmd_med = round(cmd_times[len(cmd_times) // 2], 2)
cmd_net_med = round(max(0.0, cmd_med - ping_med), 2)
edge_rss_mb = sample_edge_rss_mb()
print(f"    ipc ping median: {ping_med} ms, command median: {cmd_med} ms (net {cmd_net_med} ms), rss: {edge_rss_mb} MB", flush=True)

quit_t0 = time.time()
try:
    m.bridge.call("close", {"save": False}, timeout=15)
except Exception:
    pass
try:
    m.bridge.call("com", {"path": "Quit()"}, timeout=10)
except Exception:
    pass
m.bridge.stop()
for _ in range(20):
    if not m.solid_edge_running():
        break
    time.sleep(0.5)
quit_s = round(time.time() - quit_t0, 2)
exited_cleanly = not m.solid_edge_running()
print(f"    clean quit: {exited_cleanly} ({quit_s}s)", flush=True)

meds = [r["median_ms"] for r in runs]
p95s = [r["p95_ms"] for r in runs]
res = {
    "warmup_medians_ms": warm_meds,
    "runs": runs,
    "median_of_medians_ms": round(statistics.median(meds), 2),
    "median_of_p95_ms": round(statistics.median(p95s), 2),
    "spread": round(spread, 4),
    "ipc_ping_median_ms": ping_med,
    "cmd_median_ms": cmd_med,
    "cmd_net_median_ms": cmd_net_med,
    "edge_rss_mb": edge_rss_mb,
    "exited_cleanly": exited_cleanly,
    "quit_s": quit_s,
}
with open(out_json, "w") as f:
    json.dump(res, f, indent=2)
PY

python3 - "$SE_ROOT" "$LOG" "$OUT_JSON" "$LABEL" "$NOTES" <<'PY'
import json, os, re, statistics, subprocess, sys, time

se_root, log_path, json_path, label, notes = sys.argv[1:6]
res = json.load(open(json_path))

pat = re.compile(
    r"memdc_gl perf: \[\d+\] StretchDIBits=(\d+) \(([0-9.]+) MB, ([0-9.]+) ms(?:, dup_skip=(\d+))?\) "
    r"copy_back=(\d+/\d+/\d+/\d+/\d+) \(([0-9.]+) ms\) "
    r"swap_win=(\d+) swap_mem=(\d+) wmgl_front_swap=(\d+) flush=(\d+) finish=(\d+)"
)
pat2 = re.compile(r"memdc_gl perf2: \[\d+\] .*?seed=(\d+)/skip=(\d+)/part=(\d+) \(([0-9.]+) ms\)")
pat3 = re.compile(r"memdc_gl perf3: \[\d+\] rpix_cache=(\d+)/(\d+) \(hit ([0-9.]+) ms\).*?(?: rpix_mem=(\d+)/([0-9.]+)MB)?$")

active_stretch, active_mb, active_stretch_ms, active_dup_skip = [], [], [], []
active_cb, active_cb_ms, active_wmgl_swaps = [], [], []
seed_tot = seed_skip = seed_part = 0
seed_ms = 0.0
rpix_hit = rpix_miss = 0
rpix_hit_ms = 0.0
rpix_slots_peak = 0
rpix_mb_peak = 0.0

for line in open(log_path, errors="replace"):
    m = pat.search(line)
    if m:
        sc = int(m.group(1))
        mb = float(m.group(2))
        sms = float(m.group(3))
        ds = int(m.group(4) or 0)
        cb_tot = sum(int(x) for x in m.group(5).split("/"))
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
        continue
    m2 = pat2.search(line)
    if m2:
        seed_tot += int(m2.group(1))
        seed_skip += int(m2.group(2))
        seed_part += int(m2.group(3))
        seed_ms += float(m2.group(4))
        continue
    m3 = pat3.search(line)
    if m3:
        rpix_hit += int(m3.group(1))
        rpix_miss += int(m3.group(2))
        rpix_hit_ms += float(m3.group(3))
        if m3.group(4):
            rpix_slots_peak = max(rpix_slots_peak, int(m3.group(4)))
        if m3.group(5):
            rpix_mb_peak = max(rpix_mb_peak, float(m3.group(5)))

def avg(xs):
    return round(statistics.mean(xs), 1) if xs else 0.0

def peak(xs):
    return round(max(xs), 1) if xs else 0.0

res["perf_summary"] = {
    "stretch_avg": avg(active_stretch),
    "stretch_peak": peak(active_stretch),
    "mb_avg": avg(active_mb),
    "mb_peak": peak(active_mb),
    "stretch_ms_avg": avg(active_stretch_ms),
    "stretch_ms_peak": peak(active_stretch_ms),
    "dup_skip_tot": sum(active_dup_skip),
    "cb_avg": avg(active_cb),
    "cb_ms_avg": avg(active_cb_ms),
    "wmgl_fswap_peak": peak(active_wmgl_swaps),
    "seed_tot": seed_tot,
    "seed_skip": seed_skip,
    "seed_part": seed_part,
    "seed_ms_tot": round(seed_ms, 2),
    "rpix_hit": rpix_hit,
    "rpix_miss": rpix_miss,
    "rpix_hit_ms_tot": round(rpix_hit_ms, 2),
    "rpix_slots_peak": rpix_slots_peak,
    "rpix_mb_peak": round(rpix_mb_peak, 1),
}
with open(json_path, "w") as f:
    json.dump(res, f, indent=2)

git_rev = subprocess.check_output(["git", "-C", se_root, "rev-parse", "--short", "HEAD"], text=True).strip()
cfg = f"gl=winemetalgl, r_ui={os.environ.get('SE_RETINA_UI','?')}, r_vp={os.environ.get('SE_RETINA_VIEWPORT','?')}, dpi={os.environ.get('SE_DPI','?')}"
auto_notes = (
    f"quit={res['exited_cleanly']}({res['quit_s']}s), wmgl_fswap_peak={peak(active_wmgl_swaps)}, "
    f"spread={res['spread']*100:.1f}%, ping={res['ipc_ping_median_ms']}ms, "
    f"rss={res['edge_rss_mb']}MB, rpix={rpix_hit}/{rpix_miss}({rpix_slots_peak}s/{rpix_mb_peak:.1f}MB), "
    f"seed={seed_tot}/{seed_skip}/{seed_part}"
)
cfg_notes = notes or auto_notes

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
