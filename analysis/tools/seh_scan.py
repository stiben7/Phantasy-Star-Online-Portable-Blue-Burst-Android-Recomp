"""Find every VC7.1 SEH scope table in PsoBB.exe and list filter / __except handler addresses.

Frames are set up either by `push scopetable; call __SEH_prolog` or by an explicit
`push scopetable; push _except_handler3`. Scope table entries are {prev, filter, handler};
filter == 0 marks a __finally entry (handler is then a termination handler, called like a function).

usage: seh_scan.py exe functions.tsv out.txt
out lines:  S <scopetable> <owner_func>
            E <filter|0> <handler> <owner_func>
"""
import sys, re, struct, bisect
import pefile

SEH_PROLOG, EH3 = 0x85E5AC, 0x85B6A4

def main(exe, ftsv, out):
    pe = pefile.PE(exe); img = bytes(pe.get_memory_mapped_image()); base = pe.OPTIONAL_HEADER.ImageBase
    text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
    lo, hi = base + text.VirtualAddress, base + text.VirtualAddress + text.Misc_VirtualSize
    funcs = sorted(int(l.split('\t')[0], 16) for l in open(ftsv) if re.match(r'[0-9a-fA-F]{6,8}\t', l))
    owner = lambda a: funcs[bisect.bisect_right(funcs, a) - 1]
    tables = {}
    code = img[lo - base:hi - base]
    for m in re.finditer(rb'\x68(....)(\xe8....|\x68....)', code, re.S):
        site = lo + m.start()
        st = struct.unpack('<I', m.group(1))[0]
        nxt = m.group(2)
        if nxt[0] == 0xE8:
            if site + 5 + 5 + struct.unpack('<i', nxt[1:])[0] != SEH_PROLOG: continue
        elif struct.unpack('<I', nxt[1:])[0] != EH3: continue
        if not (base <= st < base + len(img)): continue
        tables[st] = owner(site)
    lines, nent, filters = [], 0, set()
    for st, fn in sorted(tables.items()):
        lines.append(f'S {st:x} {fn:x}')
        i = 0
        while True:
            prev, flt, hnd = struct.unpack_from('<iII', img, st - base + 12 * i)
            if i and st + 12 * i in tables: break                      # next table starts here
            if not (prev == -1 or 0 <= prev < i) or not (lo <= hnd < hi) or (flt and not lo <= flt < hi): break
            lines.append(f'E {flt:x} {hnd:x} {fn:x}'); nent += 1; i += 1
            filters.add(flt or hnd)                                  # both are called like functions
    open(out, 'w').write('\n'.join(lines) + '\n')
    fset = set(funcs)
    missing = sorted(f for f in filters if f not in fset)
    print(f'{len(tables)} scope tables, {nent} entries, {len(filters)} filter/finally blocks ({len(missing)} not Ghidra functions)')
    # extras for ExportPcode: N = export as a function of its own, A = attach block to owner
    with open(out.replace('.txt', '_extras.txt'), 'w') as w:
        for f in sorted(filters | {EH3}): w.write(f'N {f:x}\n')
        for l in lines:
            p = l.split()
            if p[0] == 'E' and p[1] != '0': w.write(f'A {p[3]} {p[2]}\n')

if __name__ == '__main__':
    main(*sys.argv[1:4])
