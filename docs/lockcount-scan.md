# Scan: Control Flow Depending on CRITICAL_SECTION Fields (Wine Semantics)

As of 2026-11-02. Purely static analysis, no Wine runs. Triggered by the confirmed bug in `view.dvx`
(`docs/selection-rect-and-viewcube.md` 7.7). The same pattern was searched across all PE modules of Solid Edge 2026.

## 1. Summary

- Real checks that behave differently under Wine exist at only **19 sites in 6 modules**. All of them check
  `CRITICAL_SECTION.LockCount == 0` immediately after `EnterCriticalSection` and then branch with `je` into the
  "not locked" path.
- **Only 3 of these modules are loaded in the running Solid Edge process:** `view.dvx` (already fixed), `Visual.dll`
  (memory statistics thread), and `JUtil.dll` ("STOPWATCH" diagnostic window). `SEEC.dll`, `SETAL.dll`, and
  `SEPreview.ocx` were not loaded in the logged run (`re-b/mods.txt`).
- **There is no candidate for "Close Sketch".** The modules involved in exiting profile or sketch mode
  (partDcx/partDax/partDex, profDex/profDax/profhlp, jengine, control, cmdspt, CMDSPT2D, hcnstr, jmcmddcx,
  VWCMDS/vwscmds, corevw, separt.dnx, acmdutl, ToolkitPro, Visual, render, JUtil, SEClasses, sprfhlp, Edge.exe, acasm)
  were checked completely. They either have no CRITICAL_SECTION import at all (the profile/command modules only use
  SRWLock via the CRT) or all Enter sites are clean (Table 4). Thus, according to this scan, the bug when closing a
  sketch has **a different cause**.
- According to the interim status, the right-click context menu is already fixed by the view.dvx fix. There are no
  further hits for it.

## 2. Background: What Differs Under Wine

| State | Windows (Vista+): LockCount | Wine (NT4 semantics): LockCount |
|---|---|---|
| free | −1 | −1 |
| held, no waiters | −2 (bit 0 = 0 means locked) | 0 |
| held, n waiters | −2 − 4·n | n |

`RecursionCount`, `OwningThread`, and `LockSemaphore` behave identically on both systems. Under Wine, only checks on
`LockCount` in the held state diverge, such as `== 0`, `< −1`, or `(x & 1) == 0` with waiters.

## 3. Method and Coverage

Scripts in `<scratch>/re-lock/`:

1. `stats.py`: Checked all files under `Program/` (recursively, 3610) for PE headers. Result: 1183 x64 modules with
   imports, of which 427 import `(Rtl)(Try)EnterCriticalSection` (from kernel32, api-ms-win-core-synch-*, or ntdll).
   451 32-bit PEs were skipped because they do not run in the 64-bit process.
2. `sites.py`: Counted all `call [rip+IAT]` and `jmp [rip+IAT]` to Enter, TryEnter, Leave, and Init:
   8720 + 37 direct Enter/TryEnter calls and 634 tail-jmp thunks.
3. `blob.py`: Identifies wrappers in 3 levels: small functions (≤ 0x80 or ≤ 0x60 bytes) calling Enter, tail-jmp thunks,
   and wrappers of wrappers, e.g., `view.dvx 0x16740` and `ToolkitPro CXTPLockGuard`. This yields a total of
   **124,506 call sites** (direct and via wrappers). For each site, a code window (function start or −0xC0 to +0x120)
   was written into a blob and disassembled **once** with `objdump -M intel`.
4. `ana.py` / `ana2.py`: Symbolic evaluation per site. The scripts track registers, stack slots, memory loads, and
   global RIP-relative addresses to determine the CS address in argument `rcx`. For wrappers, the wrapper body is
   executed as well so that guard objects storing a pointer to the lock object are recognized. Afterward, they search
   for every memory access to CS+0x8, +0xC, +0x10, or +0x18:
   - `ana.py`: up to 30 instructions after the call, stopping at the next call/jmp/ret;
   - `ana2.py`: up to 80 instructions, continuing across further calls (volatile registers are invalidated), plus all
     accesses **before** the call within the same window.

   The CS address remained undetermined at 1168 out of 124,506 sites. In loaded modules, this affects 11 sites in
   Visual/render: conditional Enter functions that return a pointer, checked manually and unremarkable.
5. In addition, there is a coarse pattern filter independent of CS tracking (`loose.json`): `cmp/test DWORD [..], 0/−1/−2/1`
   with `jcc` within the first 8 instructions after each Enter. Unresolved cases with matching offsets were checked
   manually: no further hits.
6. `expw.py` / `impw.py`: **Cross-module** wrappers, i.e., 284 exported lock functions, e.g.,
   `sealloc!JSEAllocCriticalSection::ScopedEnterAndLeave`, `ToolkitPro!CXTPLockGuard::LockThread`, DCubed `mutex::lock`,
   `libtcsoacommon!ScopedCriticalSection`. Their 1882 call sites across all x64 modules were checked for
   `cmp/test DWORD [reg+8|C|10|18]` with `jcc`: **0 hits**. Nobody imports `ScopedEnterAndLeave`.
   view.dvx 0x16740 is an inlined copy of the same guard (`JSEAllocCriticalSection` = `{bool ok; CRITICAL_SECTION cs}`
   at +8, so LockCount = lock_object+0x10).

Method verification: Both known view.dvx sites (0xb50c, 0xb84c) are found.

## 4. Hits

### 4.1 Real Hits (Wine-Dependent)

| Module | loaded | Call → Check | Function / Purpose | Field | Condition | Wine-dependent | Consequence under Wine |
|---|---|---|---|---|---|---|---|
| view.dvx | yes | 0xb4fe → 0xb50c | 0xb4a0, table of live JViews (std::set, lock 0x86500) | LockCount (lock_object+0x10) | `== 0 → je 0xb651` | **yes** | already fixed (7.7) |
| view.dvx | yes | 0xb83e → 0xb84c | 0xb7e0, insert/lookup in JView table | LockCount | `== 0 → je 0xb991` (NULL) | **yes** | already fixed (7.7): HUD, cube, rectangle, context menu |
| Visual.dll | yes | 0x439845 → 0x439854 | Thread 0x439680: memory monitor (GetSystemInfo, GlobalMemoryStatusEx, GetGuiResources, VirtualQuery; key `"mem[1]:commit"`), global CS 0x8efbf0 | LockCount (0x8efbf8) | `== 0 → je 0x439a1f` (Leave, Sleep 2000, next iteration) | **yes** | Memory statistics are never inserted into the table (0x8efc18). No infinite loop and no hang; the loop runs every 2 s anyway. Harmless, no UI impact. |
| JUtil.dll | yes | 0xa28eb → 0xa28fa | 0xa1f40 = WindowProc of diagnostic window "STOPWATCH" (STOPWATCH.INI), key `R` (0x52) | LockCount (0x17c568, CS 0x17c560) | `== 0 → je 0xa2908` (reset 0xa3cf0 skipped) | **yes** | Stopwatch reset does not work. Diagnostics only. |
| JUtil.dll | yes | 0xa2927 → 0xa2931 | same, Space key (0x20) | LockCount | `== 0 → je 0xa29c4` (start/stop via QueryPerformanceCounter skipped) | **yes** | Stopwatch does not start/stop. Diagnostics only. |
| SEPreview.ocx | no | 0x17bdb6 → 0x17bdc3 | Memory monitor thread as in Visual (`"mem[1]:commit"`) | LockCount (global 0x511570) | `== 0 → je 0x17beb0` | **yes** | Statistics missing. Harmless. |
| SEEC.dll | no | 0x55ed75 → 0x55ed86 | 0x55ed30: state machine with events (SetEvent/ResetEvent), CS = object+8 | LockCount | `== 0 → je 0x55ee5f` | **yes** | State transitions and events are skipped (Teamcenter integration) |
| SEEC.dll | no | 0x55eba2, 0x55ec83, 0x55eff2, 0x55f142, 0x55f2bf (guard 0x55e560) → 0x55ebad, 0x55ec8e, 0x55effd, 0x55f150, 0x55f2cd | methods of the same class | LockCount ([guard]+8) | `== 0 → je` | **yes** | same |
| SETAL.dll | no | 0x197fe5 → 0x197ff6, and 0x197e0a/0x197ef3/0x198262/0x1983b2/0x19852f (guard 0x1955a0) → 0x197e15/0x197efe/0x19826d/0x1983c0/0x19853d | same code as SEEC (statically linked library) | LockCount | `== 0 → je` | **yes** | same, Teamcenter only |

The pattern is identical everywhere: a guard object (`mov [rsp+x],1` as EH state) acquires the lock, followed by
`if (cs.LockCount)`. This corresponds to an inlined "is locked?" assuming Vista semantics. Under Wine the value is 0,
so the locked branch is skipped.

### 4.2 Analysis Hits Discarded Manually (Not CS Field Accesses)

| Module | Site | Reason |
|---|---|---|
| asmds.dll | 0x16b50, 0x6329a/0x6329e | Fallthrough past tail-`jmp LeaveCriticalSection` into the next function |
| IEACAD.dll | 0x283a46/0x283ada/0x283ae5 | CS pointer is in `[rdi+0xab0]`, access is to object field `+0xab8` (byte flag) |
| IEACAD.dll | 0x112f80a ff. | Register reloaded, not CS |
| libpoco.dll | 0x116e4b et al. | `lock inc [rbx+8]` = reference counter of another object |
| partDax/partDex/AEASM/DOCEXT/CAMPro/SEEC/autosketch/view.dvx (0x4c6b7, 0x4caa7) | `movups [rsp+0x70]` | Zeroing a stack CS **before** `InitializeCriticalSectionEx` (static library routine) |
| dcu2d7x/dcux2d*/dcuxcl* | `mov rax,[rax+0x18]` | Fallthrough past tail-`jmp` into the next function |
| TD_DbRoot, D3DCompiler_47, CCM_MeshToolkit, Conlin, ieasse, StdParts, PartFinder, DynMotionSolver, CrossCadWare, libgallium_wgl, ProESEServerSide | various | Register reassigned in between or struct copy, not a CS field |

### 4.3 Coverage of Modules Relevant to "Close Sketch"

All are loaded in the run except `cnstr2d.dax` and `ProfileReader.dll`.

| Module | Enter imports | checked sites (direct / via wrapper) | Hits |
|---|---|---|---|
| partDcx.dll | 11 | 11 / 0 | 0 |
| partDax.dll | 12 | 12 / 0 | 0 (only 4.2) |
| partDex.dll | 13 | 13 / 2 | 0 (only 4.2) |
| partSvc / partutl / partbrp | 1 / 1 / 3 | 1/0, 1/2, 3/0 | 0 |
| jengine.dll | 16 | 16 / 4 | 0 |
| control.dll | 16 | 16 / 3 | 0 |
| acmdutl.dll | 6 | 6 / 2 | 0 |
| view.dvx | 13 | 13 / 2 | only the 2 known ones |
| Visual.dll | 127 | 126 / 71 | 1 (memory statistics) |
| render.dll | 57 | 57 / 10 | 0 |
| JUtil.dll | 6 | 6 / 5 | 2 (STOPWATCH) |
| ToolkitPro2410vc170x64U.dll (Ribbon/XTPToolBar) | 20 | 17 / 282 | 0 |
| profDex, profDax, profhlp, cmdspt, CMDSPT2D, hcnstr, jmcmddcx, VWCMDS.DCX, vwscmds.dcx, corevw.dvx, separt.dnx, SEClasses, sprfhlp, FWKAUTO, GEOM2DSVC, acasm.dcx, partDcxdm, partmnk, partPS, Edge.exe | **0** (only `AcquireSRWLockExclusive` from CRT or none at all) | – | 0, pattern impossible there |

## 5. Proposed Byte Patches (in the Style of view.dvx)

Replacement: replace conditional jump with a NOP of equal length, i.e., `0f 84 xx xx xx xx` → `66 0f 1f 44 00 00` and
`74 xx` → `66 90`. Verify expected bytes beforehand. All modules have ImageBase 0x180000000; RVA = address − base.
File offsets apply to the original files. At runtime, patching is done at `module_base + RVA`.

| Priority | Module | RVA jcc | File offset | expected | replacement | preceding `cmp` (check bytes) |
|---|---|---|---|---|---|---|
| done | view.dvx | 0xb510 | 0xa910 | `0f 84 3b 01 00 00` | `66 0f 1f 44 00 00` | 0xb50c `83 78 10 00` |
| done | view.dvx | 0xb850 | 0xac50 | `0f 84 3b 01 00 00` | `66 0f 1f 44 00 00` | 0xb84c `83 78 10 00` |
| optional | Visual.dll | 0x43985b | 0x438c5b | `0f 84 be 01 00 00` | `66 0f 1f 44 00 00` | 0x439854 `83 3d 9d 63 4b 00 00` |
| optional | JUtil.dll | 0xa2901 | 0xa1d01 | `74 05` | `66 90` | 0xa28fa `83 3d 67 9c 0d 00 00` |
| optional | JUtil.dll | 0xa2938 | 0xa1d38 | `0f 84 86 00 00 00` | `66 0f 1f 44 00 00` | 0xa2931 `83 3d 30 9c 0d 00 00` |
| Teamcenter only | SEEC.dll | 0x55ed8a | 0x55e18a | `0f 84 cf 00 00 00` | `66 0f 1f 44 00 00` | 0x55ed86 `83 7b 08 00` |
| Teamcenter only | SEEC.dll | 0x55ebb1 / 0x55ec92 / 0x55f001 / 0x55f154 / 0x55f2d1 | 0x55dfb1 / 0x55e092 / 0x55e401 / 0x55e554 / 0x55e6d1 | `74 4d` / `74 74` / `74 25` / `74 25` / `74 4b` | `66 90` | `83 78 08 00` 4 bytes before each |
| Teamcenter only | SETAL.dll | 0x197ffa | 0x1973fa | `0f 84 cf 00 00 00` | `66 0f 1f 44 00 00` | 0x197ff6 `83 7b 08 00` |
| Teamcenter only | SETAL.dll | 0x197e19 / 0x197f02 / 0x198271 / 0x1983c4 / 0x198541 | 0x197219 / 0x197302 / 0x197671 / 0x1977c4 / 0x197941 | `74 4d` / `74 74` / `74 25` / `74 25` / `74 4b` | `66 90` | `83 78 08 00` 4 bytes before each |
| not needed | SEPreview.ocx | 0x17bdca | 0x17b1ca | `0f 84 e0 00 00 00` | `66 0f 1f 44 00 00` | 0x17bdc3 `83 3d a6 57 39 00 00` |

None of these patches help for "Close Sketch", not even the optional ones (statistics and diagnostic window).

**Fundamental alternative:** Instead of individual patches, Wine's `RtlEnterCriticalSection` could emulate Vista
semantics (`LockCount != 0` when held). That is an invasive change in ntdll with risk to Wine itself. After this scan,
it is not worth it because only the sites listed above exist.

## 6. Scan Limitations

- Not covered are Enter calls via function pointers set at runtime (28 `mov reg,[IAT]` loads, not checked individually),
  virtual lock methods (`ILock` vtables), and addresses obtained via `GetProcAddress`. Also not covered: reads of CS
  fields in functions without an Enter in range, e.g., a separate `IsLocked()` that only accesses the object.
- Wrappers were only recognized up to 0x80 bytes and 3 levels. Larger lock functions count as direct sites. Their callers
  were only checked via the coarse pattern filter (3.5) and the export check (3.6).
- Other differences between Wine and Windows (SRWLock internals, condition variables, message ordering) were not the
  subject of this scan. For "Close Sketch", the next step needed is a runtime trace of the command path:
  XTPToolBar → WM_COMMAND → command in the profile module (profDex/partDcx) → Recompute/exit environment. It will show
  where the flow silently stops.
