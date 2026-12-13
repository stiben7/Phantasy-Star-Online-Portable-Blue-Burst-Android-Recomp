#!/usr/bin/env python3
"""Make the recompiler's input (all.pcode.gz) without Ghidra.

usage: export_pcode.py PsoBB_clean.exe recomp/profile/psobb.profile.gz out.pcode.gz

The profile holds what Ghidra's analysis found (function entries and bodies, the targets of
switch tables and other computed jumps, where instructions start, and the register and user-op
tables): addresses only, no code. The instructions themselves are decoded from your exe with
SLEIGH (pypcode, the decoder Ghidra uses), so the output matches analysis/scripts/ExportPcode.java.
make_profile.py writes the profile from a Ghidra export."""
import gzip, hashlib, sys
import pefile, pypcode

RAM_SPACE_ID = 0x1a1   # how Ghidra prints the ram space in LOAD/STORE's first input
# Ghidra's PcodeOp.getMnemonic() names that differ from SLEIGH's opcode names
GHIDRA_NAME = {'FLOAT_FLOAT2FLOAT': 'FLOAT2FLOAT', 'FLOAT_INT2FLOAT': 'INT2FLOAT', 'FLOAT_TRUNC': 'TRUNC',
               'FLOAT_ROUND': 'ROUND', 'FLOAT_CEIL': 'CEIL', 'FLOAT_FLOOR': 'FLOOR'}

def vn(v):
    if v is None: return '-'
    s = {'const': 'c', 'register': 'r', 'unique': 'u', 'ram': 'm'}.get(v.space.name, v.space.name)
    return f'{s}:{v.offset:x}:{v.size}'

def main():
    exe, profile, out = sys.argv[1:4]
    data = open(exe, 'rb').read()
    lines = gzip.open(profile, 'rt').read().splitlines()
    want = lines[0].split()[1]
    have = hashlib.sha256(data).hexdigest()
    if have != want:
        sys.exit(f'{exe} is not the exe this profile was made for\n  sha256 {have}\n  wanted {want}\n'
                 'Make it with analysis/tools/make_clean.py from the Ephinea PsoBB.exe the README names.')
    pe = pefile.PE(data=data)
    img, base = pe.get_memory_mapped_image(), pe.OPTIONAL_HEADER.ImageBase
    ctx = pypcode.Context('x86:LE:32:default')
    cache = {}

    def decode(addr):   # (length, [P lines]) of the instruction at addr
        r = cache.get(addr)
        if r is None:
            off = addr - base
            tx = ctx.translate(img[off:off + 16], addr, max_instructions=1)
            ops, n = [], 0
            for op in tx.ops:
                if op.opcode == pypcode.OpCode.IMARK:
                    n = op.inputs[0].size; continue
                parts = [vn(v) for v in op.inputs]
                if op.opcode in (pypcode.OpCode.LOAD, pypcode.OpCode.STORE):
                    parts[0] = f'c:{RAM_SPACE_ID:x}:{op.inputs[0].size}'
                name = GHIDRA_NAME.get(op.opcode.name, op.opcode.name)
                ops.append(' '.join(['P', name, vn(op.output)] + parts))
            if len(cache) > 200000: cache.clear()
            r = cache[addr] = (n, ops)
        return r

    w = gzip.open(out, 'wt', compresslevel=6, newline='\n')
    nfunc = nins = 0
    runs, targets = [], {}   # the current function's instruction runs and computed-jump targets

    def flush():
        nonlocal nins
        for start, count in runs:
            x = start
            for _ in range(count):
                n, ops = decode(x)
                if n == 0: sys.exit(f'cannot decode the instruction at {x:x}')
                w.write(f'I {x:x} {n}\n')
                for p in ops: w.write(p + '\n')
                t = targets.get(x)
                if t is not None: w.write(t + '\n')
                x += n; nins += 1
        runs.clear(); targets.clear()

    for l in lines[1:]:
        k = l[0]
        if k == 'I':
            a, c = l.split()[1:3]; runs.append((int(a, 16), int(c)))
        elif k == 'T':
            targets[int(l.split()[1], 16)] = l
        else:
            if k == 'F': flush(); nfunc += 1
            w.write(l + '\n')
    flush()
    w.close()
    print(f'{nfunc} functions, {nins} instructions -> {out}')

if __name__ == '__main__':
    main()
