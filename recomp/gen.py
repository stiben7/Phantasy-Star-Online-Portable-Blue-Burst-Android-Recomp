"""p-code -> C generator for the PsoBB static recompiler (first version: integer subset).

Input: the text file written by analysis/scripts/ExportPcode.java.
Output: one C file with a function f_<entry>(Cpu *c) per guest function, plus a dispatch table.

Execution model (see runtime/recomp.h):
  * guest memory is one 4 GB region; guest address a lives at G + a
  * registers live in c->r[], indexed by Ghidra's register-space offsets (so EAX/AX/AL overlap)
  * unique (temporary) varnodes become C locals
  * guest CALL/RETURN map to C call/return; the x86 stack itself stays in guest memory
"""
import sys, collections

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
UT = {1: 'uint8_t', 2: 'uint16_t', 4: 'uint32_t', 8: 'uint64_t'}
ST = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t', 8: 'int64_t'}

class Unsupported(Exception):
    pass

class Gen:
    def __init__(self, regs, userops, funcs):
        self.regs, self.userops, self.funcs = regs, userops, funcs
        self.by_entry = {f.entry: f for f in funcs}

    # ---- varnode access -------------------------------------------------
    def rd(self, v):
        if v.size not in UT: raise Unsupported(f'read size {v.size}')
        if v.space == 'c':
            return f'(({UT[v.size]}){v.off:#x}ull)'
        if v.space == 'r':
            return f'R{v.size * 8}({v.off:#x})'
        if v.space == 'u':
            self.uniques[v.off] = max(self.uniques.get(v.off, 0), v.size)
            return f'(({UT[v.size]})u_{v.off:x})'
        if v.space == 'm':
            return f'LD{v.size * 8}({v.off:#x}u)'
        raise Unsupported(f'space {v.space}')

    def wr(self, v, expr):
        if v.size not in UT: raise Unsupported(f'write size {v.size}')
        if v.space == 'r':
            return f'W{v.size * 8}({v.off:#x}, {expr});'
        if v.space == 'u':
            self.uniques[v.off] = max(self.uniques.get(v.off, 0), v.size)
            return f'u_{v.off:x} = ({UT[v.size]})({expr});'
        if v.space == 'm':
            return f'ST{v.size * 8}({v.off:#x}u, {expr});'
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
        if opc == 'INT_LEFT': return self.wr(out, f'SHL({R(a[0])}, {R(a[1])}, {a[0].size * 8})')
        if opc == 'INT_RIGHT': return self.wr(out, f'SHR({R(a[0])}, {R(a[1])}, {a[0].size * 8})')
        if opc == 'INT_SRIGHT': return self.wr(out, f'SAR({S(a[0])}, {R(a[1])}, {a[0].size * 8})')
        if opc == 'INT_CARRY': return self.wr(out, f'({UT[a[0].size]})({R(a[0])} + {R(a[1])}) < {R(a[0])}')
        if opc == 'INT_SCARRY': return self.wr(out, f'SCARRY{a[0].size * 8}({R(a[0])}, {R(a[1])})')
        if opc == 'INT_SBORROW': return self.wr(out, f'SBORROW{a[0].size * 8}({R(a[0])}, {R(a[1])})')
        if opc == 'POPCOUNT': return self.wr(out, f'__builtin_popcountll({R(a[0])})')
        if opc == 'LZCOUNT': return self.wr(out, f'LZCNT({R(a[0])}, {a[0].size * 8})')
        if opc == 'PIECE': return self.wr(out, f'((uint64_t){R(a[0])} << {a[1].size * 8}) | {R(a[1])}')
        if opc == 'SUBPIECE': return self.wr(out, f'(uint64_t){R(a[0])} >> {a[1].off * 8}')
        if opc == 'LOAD': return self.wr(out, f'LD{out.size * 8}({R(a[1])})')
        if opc == 'STORE':
            if a[2].size not in UT: raise Unsupported(f'store size {a[2].size}')
            return f'ST{a[2].size * 8}({R(a[1])}, {R(a[2])});'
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
            return f'{{ uint32_t t = {R(a[0])}; switch (t) {{ {cases} default: JUMP_GUEST(t); return; }} }}'
        if opc == 'CALL':
            t = a[0].off
            return f'f_{t:x}(c);' if t in self.by_entry else f'CALL_GUEST({t:#x}u);'
        if opc == 'CALLIND':
            return f'CALL_GUEST({R(a[0])});'
        if opc == 'RETURN':
            return 'return;'
        if opc == 'CALLOTHER':
            name = self.userops.get(a[0].off, f'op{a[0].off}')
            args = ', '.join(R(x) for x in a[1:] if x.size in UT)
            call = f'U_{name}(c{", " if args else ""}{args})'
            return self.wr(out, call) if out else call + ';'
        raise Unsupported(opc)

    def jump_to(self, t):
        if self.f.contains(t):
            return f'goto L_{t:x};'
        if t in self.by_entry:
            return f'f_{t:x}(c); return;'          # tail call into another function
        return f'JUMP_GUEST({t:#x}u); return;'

    # ---- one function -------------------------------------------------------
    def func(self, f):
        self.f, self.uniques, self.plabels = f, {}, set()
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
        decl = ' '.join(f'uint64_t u_{o:x} = 0;' for o in sorted(self.uniques))
        return (f'void f_{f.entry:x}(Cpu *c) {{ /* {f.name} */\n  {decl}\n' + '\n'.join(body) + '\n}\n')

    def emit(self, out):
        w = open(out, 'w', newline='\n')
        w.write('#include "recomp.h"\n#pragma clang diagnostic ignored "-Wunused-label"\n\n')
        ok, bad = [], collections.Counter()
        for f in self.funcs:
            w.write(f'void f_{f.entry:x}(Cpu *c);\n')
        for f in self.funcs:
            try:
                w.write(self.func(f)); ok.append(f)
            except Unsupported as e:
                bad[str(e)] += 1
                w.write(f'void f_{f.entry:x}(Cpu *c) {{ UNSUPPORTED({f.entry:#x}u, "{e}"); }}\n')
        w.write('\nconst GuestFn recomp_table[] = {\n')
        for f in ok:
            w.write(f'  {{ {f.entry:#x}u, f_{f.entry:x} }},\n')
        w.write('  { 0, 0 }\n};\n')
        w.close()
        return ok, bad

if __name__ == '__main__':
    regs, userops, funcs = parse(sys.argv[1])
    ok, bad = Gen(regs, userops, funcs).emit(sys.argv[2])
    print(f'{len(ok)}/{len(funcs)} functions translated')
    for k, n in bad.most_common(20): print(f'  unsupported: {k} x{n}')
