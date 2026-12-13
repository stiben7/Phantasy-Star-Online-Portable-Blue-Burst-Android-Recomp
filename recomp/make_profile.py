#!/usr/bin/env python3
"""Write a profile for export_pcode.py from a Ghidra export (analysis/scripts/ExportPcode.java).

usage: make_profile.py PsoBB_clean.exe all.pcode.gz recomp/profile/psobb.profile.gz

Keeps only the analysis: the register and user-op tables, function entries and bodies, computed-jump
targets, and where each run of back-to-back instructions starts ("I <start> <count>": count
instructions, each starting where the one before it ends), plus the exe's sha256. No code: the
instructions are decoded again from the exe."""
import gzip, hashlib, sys

exe, src, out = sys.argv[1:4]
sha = hashlib.sha256(open(exe, 'rb').read()).hexdigest()
with gzip.open(src, 'rt') as f, gzip.open(out, 'wt', compresslevel=9, newline='\n') as w:
    w.write(f'S {sha}\n')
    run = None   # [start, count, next address]
    for l in f:
        k = l[0]
        if k == 'I':
            a, n = l.split()[1:3]
            a, n = int(a, 16), int(n)
            if run and run[2] == a:
                run[1] += 1; run[2] = a + n
            else:
                if run: w.write(f'I {run[0]:x} {run[1]}\n')
                run = [a, 1, a + n]
        elif k in 'RUFBT':
            if k != 'T' and run:
                w.write(f'I {run[0]:x} {run[1]}\n'); run = None
            w.write(l)
    if run: w.write(f'I {run[0]:x} {run[1]}\n')
print('wrote', out)
