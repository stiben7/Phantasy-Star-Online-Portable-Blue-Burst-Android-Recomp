"""p-code -> C generator for the PsoBB static recompiler (first version: integer subset).

Input: the text file written by analysis/scripts/ExportPcode.java.
Output: one C file with a function f_<entry>(Cpu *c) per guest function, plus a dispatch table.

Execution model (see runtime/recomp.h):
  * guest memory is one 4 GB region; guest address a lives at G + a
  * registers live in c->r[], indexed by Ghidra's register-space offsets (so EAX/AX/AL overlap)
  * unique (temporary) varnodes become C locals
  * guest CALL/RETURN map to C call/return; the x86 stack itself stays in guest memory
"""
import sys, os, collections

class Varnode:
    __slots__ = ('space', 'off', 'size')
    def __init__(self, s):
        sp, off, size = s.split(':')
        self.space, self.off, self.size = sp, int(off, 16), int(size)

class Insn:
    __slots__ = ('addr', 'length', 'ops', 'targets')
    def __init__(self, addr, length):
        self.addr, self.length, self.ops, self.targets = addr, length, [], []

class Func:
    def __init__(self, entry, name):
        self.entry, self.name, self.ranges, self.insns = entry, name, [], []
    def contains(self, a):
        return any(lo <= a < hi for lo, hi in self.ranges)

def parse(path):
    regs, userops, funcs = {}, {}, []
    f = ins = None
    import gzip
    for line in (gzip.open(path, "rt") if path.endswith(".gz") else open(path)):
        p = line.split()
        if not p: continue
        t = p[0]
        if t == 'P':
            ins.ops.append((p[1], None if p[2] == '-' else Varnode(p[2]), [Varnode(x) for x in p[3:]]))
        elif t == 'I':
            ins = Insn(int(p[1], 16), int(p[2])); f.insns.append(ins)
        elif t == 'T':
            ins.targets = [int(x, 16) for x in p[2:]]
        elif t == 'F':
            f = Func(int(p[1], 16), p[2]); funcs.append(f)
        elif t == 'B':
            f.ranges.append((int(p[1], 16), int(p[2], 16)))
        elif t == 'R':
            regs.setdefault(int(p[2], 16), {})[int(p[3])] = p[1]
        elif t == 'U':
            userops[int(p[1])] = p[2]
    return regs, userops, funcs

MASK = {1: '0xFFu', 2: '0xFFFFu', 4: '0xFFFFFFFFu', 8: '0xFFFFFFFFFFFFFFFFull'}
# 10-byte x87 values are kept as IEEE doubles (their bit pattern in a uint64_t); 16-byte SSE values
# are unsigned __int128. LD80/ST80 convert to and from the 80-bit memory format.
UT = {1: 'uint8_t', 2: 'uint16_t', 4: 'uint32_t', 8: 'uint64_t', 10: 'uint64_t', 16: 'u128'}
ST = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t', 8: 'int64_t', 16: 's128'}
ACC = {1: 8, 2: 16, 4: 32, 8: 64, 10: 64, 16: 128}       # register accessor width
MEM = {1: 8, 2: 16, 4: 32, 8: 64, 10: 80, 16: 128}       # memory accessor width
def fget(size, e):  # float value of a bit pattern
    return f'f32({e})' if size == 4 else f'f64({e})'
def fput(size, e):
    return f'b32((float)({e}))' if size == 4 else f'b64((double)({e}))'

class Unsupported(Exception):
    pass

class Gen:
    def __init__(self, regs, userops, funcs, seh=None):
        self.regs, self.userops, self.funcs = regs, userops, funcs
        self.by_entry = {f.entry: f for f in funcs}
        self.missing = set()   # constant call/jump targets with no recompiled function
        # __except blocks: handler address -> owning function (from analysis/tools/seh_scan.py)
        self.resume = {}
        for line in open(seh) if seh else []:
            p = line.split()
            if p and p[0] == 'E' and p[1] != '0':
                h, owner = int(p[2], 16), int(p[3], 16)
                f = self.by_entry.get(owner)
                if f and f.contains(h): self.resume[h] = owner
                else: print(f'warning: __except block {h:x} not inside {owner:x}')
        # functions whose entry notifies the runtime: probe_hit(addr) (recomp/probes.txt)
        pf = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'probes.txt')
        self.probes = {int(l.split()[0], 16) for l in open(pf) if l.strip() and not l.startswith('#')} if os.path.exists(pf) else set()
        self.resume_by_owner = collections.defaultdict(list)
        for h, o in self.resume.items(): self.resume_by_owner[o].append(h)

    # ---- varnode access -------------------------------------------------
    def rd(self, v):
        if v.size not in UT: raise Unsupported(f'read size {v.size}')
        if v.space == 'c':
            if v.size > 8: raise Unsupported(f'const size {v.size}')
            return f'(({UT[v.size]}){v.off:#x}ull)'
        if v.space == 'r':
            return f'R{ACC[v.size]}({v.off:#x})'
        if v.space == 'u':
            if v.off in self.ubuf:                      # temp read/written in overlapping slices
                base = self.ubuf[v.off]
                return f'rd{ACC[v.size]}_b(ub_{base:x} + {v.off - base})'
            self.uniques[v.off] = max(self.uniques.get(v.off, 0), v.size)
            return f'(({UT[v.size]})u_{v.off:x})'
        if v.space == 'm':
            return f'LD{MEM[v.size]}({v.off:#x}u)'
        raise Unsupported(f'space {v.space}')

    def wr(self, v, expr):
        if v.size not in UT: raise Unsupported(f'write size {v.size}')
        if v.space == 'r':
            return f'W{ACC[v.size]}({v.off:#x}, {expr});'
        if v.space == 'u':
            if v.off in self.ubuf:
                base = self.ubuf[v.off]
                return f'wr{ACC[v.size]}_b(ub_{base:x} + {v.off - base}, {expr});'
            self.uniques[v.off] = max(self.uniques.get(v.off, 0), v.size)
            return f'u_{v.off:x} = ({UT[v.size]})({expr});'
        if v.space == 'm':
            return f'ST{MEM[v.size]}({v.off:#x}u, {expr});'
        raise Unsupported(f'write space {v.space}')

    def s(self, v):  # signed read
        return f'(({ST[v.size]}){self.rd(v)})'

    # ---- one p-code op ----------------------------------------------------
    def op(self, ins, idx, opc, out, ins_):
        a = ins_
        R, S = self.rd, self.s
        bin_ = {'INT_ADD': '+', 'INT_SUB': '-', 'INT_MULT': '*', 'INT_AND': '&', 'INT_OR': '|', 'INT_XOR': '^',
                'BOOL_AND': '&', 'BOOL_OR': '|', 'BOOL_XOR': '^'}
        cmp_ = {'INT_EQUAL': '==', 'INT_NOTEQUAL': '!=', 'INT_LESS': '<', 'INT_LESSEQUAL': '<='}
        scmp = {'INT_SLESS': '<', 'INT_SLESSEQUAL': '<='}
        if opc == 'COPY': return self.wr(out, R(a[0]))
        if opc in bin_: return self.wr(out, f'{R(a[0])} {bin_[opc]} {R(a[1])}')
        if opc in cmp_: return self.wr(out, f'{R(a[0])} {cmp_[opc]} {R(a[1])}')
        if opc in scmp: return self.wr(out, f'{S(a[0])} {scmp[opc]} {S(a[1])}')
        if opc == 'INT_DIV': return self.wr(out, f'{R(a[0])} / {R(a[1])}')
        if opc == 'INT_REM': return self.wr(out, f'{R(a[0])} % {R(a[1])}')
        if opc == 'INT_SDIV': return self.wr(out, f'{S(a[0])} / {S(a[1])}')
        if opc == 'INT_SREM': return self.wr(out, f'{S(a[0])} % {S(a[1])}')
        if opc == 'INT_NEGATE': return self.wr(out, f'~{R(a[0])}')
        if opc == 'INT_2COMP': return self.wr(out, f'-{R(a[0])}')
        if opc == 'BOOL_NEGATE': return self.wr(out, f'!{R(a[0])}')
        if opc == 'INT_ZEXT': return self.wr(out, R(a[0]))
        if opc == 'INT_SEXT': return self.wr(out, f'({ST[out.size]}){S(a[0])}')
        if opc in ('INT_LEFT', 'INT_RIGHT'):
            w, t, o = a[0].size * 8, UT[a[0].size], '<<' if opc == 'INT_LEFT' else '>>'
            return self.wr(out, f'((uint64_t){R(a[1])} >= {w} ? ({t})0 : ({t})({R(a[0])} {o} {R(a[1])}))')
        if opc == 'INT_SRIGHT':
            w = a[0].size * 8
            return self.wr(out, f'({S(a[0])} >> ((uint64_t){R(a[1])} >= {w} ? {w - 1} : {R(a[1])}))')
        if opc == 'INT_CARRY': return self.wr(out, f'({UT[a[0].size]})({R(a[0])} + {R(a[1])}) < {R(a[0])}')
        if opc == 'INT_SCARRY': return self.wr(out, f'SCARRY{a[0].size * 8}({R(a[0])}, {R(a[1])})')
        if opc == 'INT_SBORROW': return self.wr(out, f'SBORROW{a[0].size * 8}({R(a[0])}, {R(a[1])})')
        if opc == 'POPCOUNT': return self.wr(out, f'__builtin_popcountll({R(a[0])})')
        if opc == 'LZCOUNT': return self.wr(out, f'LZCNT({R(a[0])}, {a[0].size * 8})')
        if opc == 'PIECE':
            if 10 in (a[0].size, a[1].size): raise Unsupported('PIECE of x87 value')
            return self.wr(out, f'((u128){R(a[0])} << {a[1].size * 8}) | {R(a[1])}')
        if opc == 'SUBPIECE':
            if a[0].size == 10: raise Unsupported('SUBPIECE of x87 value')
            return self.wr(out, f'({UT[max(a[0].size, 8)]}){R(a[0])} >> {a[1].off * 8}')
        if opc == 'LOAD': return self.wr(out, f'LD{MEM[out.size]}({R(a[1])})')
        if opc == 'STORE':
            if a[2].size not in UT: raise Unsupported(f'store size {a[2].size}')
            return f'ST{MEM[a[2].size]}({R(a[1])}, {R(a[2])});'
        # ---- floating point (x87 values are doubles; float32/64 use their own precision) ----
        fbin = {'FLOAT_ADD': '+', 'FLOAT_SUB': '-', 'FLOAT_MULT': '*', 'FLOAT_DIV': '/'}
        fcmp = {'FLOAT_EQUAL': '==', 'FLOAT_NOTEQUAL': '!=', 'FLOAT_LESS': '<', 'FLOAT_LESSEQUAL': '<='}
        if opc in fbin:
            return self.wr(out, fput(out.size, f'{fget(a[0].size, R(a[0]))} {fbin[opc]} {fget(a[1].size, R(a[1]))}'))
        if opc in fcmp:
            return self.wr(out, f'{fget(a[0].size, R(a[0]))} {fcmp[opc]} {fget(a[1].size, R(a[1]))}')
        if opc == 'FLOAT_NAN': return self.wr(out, f'__builtin_isnan({fget(a[0].size, R(a[0]))})')
        if opc == 'FLOAT_NEG': return self.wr(out, fput(out.size, f'-{fget(a[0].size, R(a[0]))}'))
        if opc == 'FLOAT_ABS': return self.wr(out, fput(out.size, f'__builtin_fabs({fget(a[0].size, R(a[0]))})'))
        if opc == 'FLOAT_SQRT': return self.wr(out, fput(out.size, f'__builtin_sqrt({fget(a[0].size, R(a[0]))})'))
        if opc == 'FLOAT2FLOAT': return self.wr(out, fput(out.size, fget(a[0].size, R(a[0]))))
        if opc == 'INT2FLOAT': return self.wr(out, fput(out.size, f'(double){S(a[0])}'))
        if opc == 'TRUNC': return self.wr(out, f'ftoi{out.size * 8}({fget(a[0].size, R(a[0]))})')
        # x87 FIST rounds with the control word's RC field; Ghidra models it as ROUND then TRUNC
        if opc == 'ROUND': return self.wr(out, fput(out.size, f'fround_rc(c, {fget(a[0].size, R(a[0]))})'))
        if opc in ('CEIL', 'FLOOR'):
            return self.wr(out, fput(out.size, f'__builtin_{opc.lower()}({fget(a[0].size, R(a[0]))})'))
        if opc in ('BRANCH', 'CBRANCH'):
            t = a[0]
            if t.space == 'c':  # relative p-code index inside this instruction
                rel = t.off - (1 << (t.size * 8)) if t.off >> (t.size * 8 - 1) else t.off
                lbl = f'P_{ins.addr:x}_{idx + rel}'
                self.plabels.add(lbl); jump = f'goto {lbl};'
            else:
                jump = self.jump_to(t.off)
            return jump if opc == 'BRANCH' else f'if ({R(a[1])}) {{ {jump} }}'
        if opc == 'BRANCHIND':
            cases = ' '.join(f'case {x:#x}u: goto L_{x:x};' for x in ins.targets if self.f.contains(x))
            return f'{{ uint32_t t = {R(a[0])}; switch (t) {{ {cases} default: JUMP_GUEST(t); {self.ret} }} }}'
        if opc == 'CALL':
            t = a[0].off
            if t not in self.by_entry and t < 0xFE000000: self.missing.add(t)
            return f'f_{t:x}(c);' if t in self.by_entry else f'CALL_GUEST({t:#x}u);'
        if opc == 'CALLIND':
            return f'CALL_GUEST({R(a[0])});'
        if opc == 'RETURN':
            return self.ret
        if opc == 'CALLOTHER':
            name = self.userops.get(a[0].off, f'op{a[0].off}')
            if name.startswith('cpuid'): name = 'cpuid'          # leaf is in EAX; one helper does all
            sig = (UT[out.size] if out else 'void', tuple(UT[x.size] for x in a[1:]))
            if self.uop_sigs.setdefault(name, sig) != sig: raise Unsupported(f'userop {name} signature')
            args = ', '.join(R(x) for x in a[1:])
            call = f'U_{name}(c{", " if args else ""}{args})'
            return self.wr(out, call) if out else call + ';'
        raise Unsupported(opc)

    def jump_to(self, t):
        if self.f.contains(t):
            return f'goto L_{t:x};'
        if t in self.by_entry:
            return f'f_{t:x}(c); {self.ret}'          # tail call into another function
        if t < 0xFE000000: self.missing.add(t)
        return f'JUMP_GUEST({t:#x}u); {self.ret}'

    # ---- one function -------------------------------------------------------
    def func(self, f):
        self.f, self.uniques, self.plabels = f, {}, set()
        hs = sorted(self.resume_by_owner.get(f.entry, []))
        self.ret = 'SEH_RET' if hs else 'return;'
        # Temps accessed at more than one offset inside the same range share a byte buffer.
        spans = sorted({(v.off, v.size) for ins in f.insns for _, o, a in ins.ops
                        for v in ([o] if o else []) + a if v.space == 'u'})
        self.ubuf, bufs, group = {}, {}, []
        def close_group():
            if len({o for o, _ in group}) > 1:
                base = group[0][0]; bufs[base] = max(o + n for o, n in group) - base
                for o, _ in group: self.ubuf[o] = base
        end = -1
        for o, n in spans:
            if o >= end and group: close_group(); group = []
            group.append((o, n)); end = max(end, o + n)
        if group: close_group()
        body = []
        for k, ins in enumerate(f.insns):
            body.append(f'L_{ins.addr:x}: (void)0;')
            for idx, (opc, out, a) in enumerate(ins.ops):
                body.append(f'  P_{ins.addr:x}_{idx}: ' + self.op(ins, idx, opc, out, a))
            body.append(f'  P_{ins.addr:x}_{len(ins.ops)}: (void)0;')
            # fall through to the next instruction unless it ends a block (C goto handles layout)
            nxt = ins.addr + ins.length
            if k == len(f.insns) - 1 or f.insns[k + 1].addr != nxt:
                if not ins.ops or ins.ops[-1][0] not in ('BRANCH', 'RETURN', 'BRANCHIND'):
                    body.append('  ' + self.jump_to(nxt))
        decl = ' '.join(f'{UT[n]} u_{o:x} = 0;' for o, n in sorted(self.uniques.items()))
        decl += ' '.join(f' uint8_t ub_{o:x}[{n}] = {{0}};' for o, n in sorted(bufs.items()))
        pro = ''
        if hs:
            cases = ' '.join(f'case {h:#x}u: goto L_{h:x};' for h in hs)
            pro = f'  SEH_FRAME({f.entry:#x}u) {{ switch (rf_.target) {{ {cases} default: guest_bad_resume(c, rf_.target); }} }}\n'
        if f.entry in HOOKS: pro += f'  guest_hook(c, {f.entry:#x}u);\n'
        if f.entry in self.probes: pro = f'  probe_hit(c, {f.entry:#x}u);\n' + pro
        return (f'void f_{f.entry:x}(Cpu *c) {{ /* {f.name} */\n  {decl}\n{pro}' + '\n'.join(body) + '\n}\n')

    def emit(self, outdir, per_file=400):
        """Write outdir/funcs.h, outdir/part_NNN.c (per_file functions each) and outdir/table.c."""
        import os
        os.makedirs(outdir, exist_ok=True)
        funcs = sorted(self.funcs, key=lambda f: f.entry)
        self.uop_sigs = {}
        ok, bad, parts = [], collections.Counter(), []
        for p in range(0, len(funcs), per_file):
            name = f'part_{p // per_file:03d}.c'; parts.append(name)
            with open(os.path.join(outdir, name), 'w', newline='\n') as w:
                w.write('#include "funcs.h"\n#pragma clang diagnostic ignored "-Wunused-label"\n\n')
                for f in funcs[p:p + per_file]:
                    try:
                        w.write(self.func(f)); ok.append(f)
                    except (Unsupported, KeyError) as e:
                        e = Unsupported(f'size {e}') if isinstance(e, KeyError) else e
                        bad[str(e)] += 1
                        w.write(f'void f_{f.entry:x}(Cpu *c) {{ UNSUPPORTED({f.entry:#x}u, "{e}"); }}\n')
        with open(os.path.join(outdir, 'funcs.h'), 'w', newline='\n') as w:
            w.write('#pragma once\n#include "recomp.h"\n\n')
            for n, (ret, args) in sorted(self.uop_sigs.items()):
                w.write(f'{ret} U_{n}(Cpu *c{"".join(", " + t for t in args)});\n')
            for f in funcs:
                w.write(f'void f_{f.entry:x}(Cpu *c);\n')
        with open(os.path.join(outdir, 'table.c'), 'w', newline='\n') as w:
            w.write('#include "funcs.h"\n\nconst GuestFn recomp_table[] = {\n')
            for f in funcs:
                w.write(f'  {{ {f.entry:#x}u, f_{f.entry:x} }},\n')
            w.write('  { 0, 0 }\n};\n\nconst ResumePoint resume_table[] = {\n')
            for h, o in sorted(self.resume.items()):
                w.write(f'  {{ {h:#x}u, {o:#x}u }},\n')
            w.write('  { 0, 0 }\n};\n')
        return ok, bad

# Functions that call guest_hook(c, entry) on entry (debug tracing), from recomp/hooks.txt.
import os as _os
_hp = _os.path.join(_os.path.dirname(_os.path.abspath(__file__)), 'hooks.txt')
HOOKS = {int(l.split()[0], 16) for l in open(_hp) if l.strip() and not l.startswith('#')} if _os.path.exists(_hp) else set()

if __name__ == '__main__':
    regs, userops, funcs = parse(sys.argv[1])
    g = Gen(regs, userops, funcs, sys.argv[3] if len(sys.argv) > 3 else None)
    ok, bad = g.emit(sys.argv[2])
    print(f'{len(ok)}/{len(funcs)} functions translated')
    # Targets of direct calls/jumps that have no function (e.g. strcat jumping into strcpy's body):
    # recomp/branch_extras.txt feeds them back to ExportPcode as extra entries.
    lo, hi = 0x401000, 0x8CC000
    miss = sorted(t for t in g.missing if lo <= t < hi)
    print(f'{len(miss)} branch targets without a function')
    bp = _os.path.join(_os.path.dirname(_os.path.abspath(__file__)), 'branch_extras.txt')
    have = {l.strip() for l in open(bp)} if _os.path.exists(bp) else set()
    with open(bp, 'a') as bf:
        for t in miss:
            if f'N {t:x}' not in have: bf.write(f'N {t:x}\n')
    for k, n in bad.most_common(20): print(f'  unsupported: {k} x{n}')
