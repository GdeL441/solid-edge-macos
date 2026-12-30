#!/usr/bin/env python3
"""Reads out/times-*.txt (KSGPU_TIMES = 1): per run of launches of one size, where the time of a pass goes."""
import sys, collections
E = []
for l in open(sys.argv[1]):
    p = l.split()
    if l[0] != '#' and len(p) == 9:
        E.append((float(p[0]), float(p[1]), int(p[2]), p[3], int(p[4]), int(p[5], 16), int(p[6], 16), int(p[7]),
            int(p[8])))
E.sort()
runs, last = [], None  # a run: consecutive launches of one size, not more than 5 s apart
for i, e in enumerate(E):
    if e[3] != 'ox_launch': continue
    if last is not None and E[last][4] == e[4] and e[0] - E[last][1] < 5000: runs[-1].append(i)
    else: runs.append([i])
    last = i
for r in runs:
    if len(r) < 2: continue
    n = len(r) - 1
    part = collections.defaultdict(lambda: [0, 0.0, 0])
    own = 0.0
    big = []
    for a, b in zip(r, r[1:]):
        end = E[a][1]
        gap0 = own
        for e in E[a+1:b]:  # between two launches: our calls, and what no call covers
            x = part[e[3]]
            x[0] += 1
            x[1] += max(0, e[1] - max(e[0], end))
            x[2] += e[4]
            own += max(0, e[0] - end)
            end = max(end, e[1])
        own += max(0, E[b][0] - end)
        big.append((E[b][0] - E[a][1], own - gap0))
    L = [E[i] for i in r[:-1]]
    wall = (E[r[-1]][0] - E[r[0]][0]) / n
    gpu = sum(e[5] for e in L) / n / 1000
    launch = sum(e[1] - e[0] for e in L) / n
    prep = sum(e[6] & 0xffffffff for e in L) / n / 1000
    print(f'\n{len(r)} launches of {L[0][4]} pixels: {wall:.1f} ms per pass')
    print(f'  launch call {launch:7.1f} ms: GPU {gpu:.1f}, sending it {prep:.1f}, '
        f'waiting around it {launch - gpu - prep:.1f}; {L[-1][6] >> 32} parts')
    for k, x in sorted(part.items(), key=lambda t: -t[1][1]):
        print(f'  {k:28s} {x[1]/n:7.1f} ms, {x[0]/n:.1f} times, {x[2]/n/1e6:.0f} MB')
    sm = sum(e[7] for e in E[r[0]+1:r[-1]+1]) / n, sum(e[8] for e in E[r[0]+1:r[-1]+1]) / n / 1000
    print(f'  short calls                  {sm[1]:7.1f} ms, {sm[0]:.0f} times')
    print(f'  KeyShot itself               {own/n - sm[1]:7.1f} ms;  '
        f'longest gap between two launches {max(b[0] for b in big):.0f} ms')
