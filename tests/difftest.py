"""Differential test: run guest functions in Unicorn (reference x86) and on the phone (recompiled),
then compare results.

  python tests/difftest.py gen   <pcode.gz> <exe> <cases.bin> [max_funcs]   # pick funcs, run Unicorn
  python tests/difftest.py check <cases.bin> <phone_out.bin>                 # compare

Each case: random float/int data in a 4 KB arena; ECX, EDX and 6 stack args all point into the
arena (most leaf math functions take pointers or a this-pointer). Cases where Unicorn faults are
dropped. Compared: arena bytes (as float32 with tolerance when both are finite floats), EAX, and
ST0 (the x87 return value) when the function returns with a float pushed.
"""
import sys, gzip, struct, random, collections, pickle
import pefile
from unicorn import Uc, UcError, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import *

ARENA, ARENA_SZ = 0x30000000, 0x1000
STACK_TOP, RET = 0x0F000000, 0xDEAD0000
MAGIC = 0x46465444  # 'DTFF'

def pick(pcode, max_funcs):
    """Leaf functions (no calls / indirect jumps) that use floating point."""
    cand, f, n, leaf, flt = [], None, 0, True, False
    def flush():
        if f is not None and leaf and flt and 8 <= n <= 400: cand.append(f)
    for line in gzip.open(pcode, 'rt'):
        if line.startswith('F '):
            flush(); f, n, leaf, flt = int(line.split()[1], 16), 0, True, False
        elif line.startswith('I '): n += 1
        elif line.startswith('P '):
            op = line.split()[1]
            if op in ('CALL', 'CALLIND', 'BRANCHIND', 'CALLOTHER'): leaf = False
            if op.startswith('FLOAT') or op in ('INT2FLOAT', 'TRUNC', 'ROUND'): flt = True
    flush()
    random.Random(1).shuffle(cand)
    return sorted(cand[:max_funcs])

def load_image(exe):
    pe = pefile.PE(exe)
    base, size = pe.OPTIONAL_HEADER.ImageBase, pe.OPTIONAL_HEADER.SizeOfImage
    return base, (size + 0xFFF) & ~0xFFF, pe.get_memory_mapped_image()

def run_unicorn(img, fn, arena, ecx, edx, args):
    base, size, data = img
    mu = Uc(UC_ARCH_X86, UC_MODE_32)
    mu.mem_map(base, size); mu.mem_write(base, bytes(data[:size]))
    mu.mem_map(STACK_TOP - 0x10000, 0x10000)
    mu.mem_map(ARENA, ARENA_SZ); mu.mem_write(ARENA, arena)
    mu.mem_map(RET, 0x1000)
    esp = STACK_TOP - 0x100
    mu.mem_write(esp, struct.pack('<I', RET) + b''.join(struct.pack('<I', a) for a in args))
    mu.reg_write(UC_X86_REG_ESP, esp); mu.reg_write(UC_X86_REG_ECX, ecx); mu.reg_write(UC_X86_REG_EDX, edx)
    mu.reg_write(UC_X86_REG_FPCW, 0x027F)            # round-to-nearest, 53-bit precision
    mu.emu_start(fn, RET, count=200000)
    if mu.reg_read(UC_X86_REG_EIP) != RET: raise UcError(0)
    fpsw = mu.reg_read(UC_X86_REG_FPSW)
    top = (fpsw >> 11) & 7
    st0 = None
    if top != 0:                                      # something was left on the x87 stack
        raw = mu.reg_read(UC_X86_REG_FP0 + top)       # physical register = TOP
        m, e = raw if isinstance(raw, tuple) else (raw & ((1 << 64) - 1), raw >> 64)
        import math
        ex = e & 0x7FFF
        if ex == 0x7FFF: st0 = math.nan if m << 1 & ((1 << 64) - 1) else math.inf
        else:
            try: st0 = math.ldexp(m, ex - 16383 - 63)
            except OverflowError: st0 = math.inf
        if e >> 15 & 1: st0 = -st0
    return bytes(mu.mem_read(ARENA, ARENA_SZ)), mu.reg_read(UC_X86_REG_EAX), st0, esp

def gen(pcode, exe, out, max_funcs=200, per_func=4):
    img = load_image(exe); rng = random.Random(2)
    cases, skipped = [], collections.Counter()
    for fn in pick(pcode, max_funcs):
        for k in range(per_func):
            words = []
            for i in range(ARENA_SZ // 4):
                r = rng.random()
                words.append(struct.pack('<f', rng.uniform(-50, 50)) if r < 0.8 else struct.pack('<i', rng.randint(-8, 64)))
            arena = b''.join(words)
            ptr = lambda: ARENA + 0x100 + rng.randrange(0, ARENA_SZ - 0x400) // 16 * 16
            ecx, edx, args = ptr(), ptr(), [ptr() for _ in range(6)]
            try:
                res = run_unicorn(img, fn, arena, ecx, edx, args)
            except UcError:
                skipped[fn] += 1; continue
            cases.append(dict(fn=fn, arena=arena, ecx=ecx, edx=edx, args=args, ref=res))
    with open(out, 'wb') as w:
        w.write(struct.pack('<II', MAGIC, len(cases)))
        for c in cases:
            w.write(struct.pack('<IIII', c['fn'], c['ecx'], c['edx'], len(c['args'])))
            w.write(b''.join(struct.pack('<I', a) for a in c['args'])); w.write(c['arena'])
    pickle.dump(cases, open(out + '.ref', 'wb'))
    print(f'{len(cases)} cases over {len({c["fn"] for c in cases})} functions; {len(skipped)} functions had faulting cases')

def close(a, b):
    if a == b or (a != a and b != b): return True
    return abs(a - b) <= 1e-4 * max(1.0, abs(a), abs(b))

def check(casefile, phone):
    cases = pickle.load(open(casefile + '.ref', 'rb'))
    d = open(phone, 'rb').read(); pos = 0
    bad = collections.OrderedDict(); ok = 0
    for c in cases:
        fn, eax, has_st0, st0 = struct.unpack_from('<IIId', d, pos); pos += 20
        arena = d[pos:pos + ARENA_SZ]; pos += ARENA_SZ
        assert fn == c['fn']
        r_arena, r_eax, r_st0, _ = c['ref']
        why = []
        for i in range(0, ARENA_SZ, 4):
            if arena[i:i+4] != r_arena[i:i+4]:
                a, b = struct.unpack_from('<f', arena, i)[0], struct.unpack_from('<f', r_arena, i)[0]
                if not ((a != a and b != b) or close(a, b)):  # any NaN matches (x86 vs ARM default NaN sign)
                    why.append(f'arena+{i:#x}: got {a!r} want {b!r}'); break
        # fnstsw copies the x87 TOP field (bits 11-13) into AX; the recompiler doesn't model TOP
        if (eax ^ r_eax) & ~0x3800 == 0: eax = r_eax
        if eax != r_eax and not close(struct.unpack('<f', struct.pack('<I', eax))[0], struct.unpack('<f', struct.pack('<I', r_eax))[0]):
            why.append(f'eax {eax:#x} want {r_eax:#x}')
        if r_st0 is not None and not close(st0, r_st0): why.append(f'st0 {st0!r} want {r_st0!r}')
        if why: bad.setdefault(c['fn'], why)
        else: ok += 1
    fns = {c['fn'] for c in cases}
    print(f'{ok}/{len(cases)} cases match; {len(fns) - len(bad)}/{len(fns)} functions fully match')
    for fn, why in list(bad.items())[:25]: print(f'  {fn:08x}: {"; ".join(why)}')

if __name__ == '__main__':
    if sys.argv[1] == 'gen': gen(sys.argv[2], sys.argv[3], sys.argv[4], *(int(x) for x in sys.argv[5:]))
    else: check(sys.argv[2], sys.argv[3])
