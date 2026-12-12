"""Find code addresses that are referenced only from data (initializer tables, vtables, callback
tables) and are not inside any function Ghidra created. Writes "N <addr>" lines for ExportPcode.

usage: find_code_ptrs.py exe all.pcode.gz out_extras.txt [existing_extras.txt]
"""
import sys, gzip, struct, bisect
import pefile

def main(exe, pcode, out, existing=None):
    pe = pefile.PE(exe); img = bytes(pe.get_memory_mapped_image()); base = pe.OPTIONAL_HEADER.ImageBase
    text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
    lo, hi = base + text.VirtualAddress, base + text.VirtualAddress + text.Misc_VirtualSize
    ranges, entries = [], set()
    for line in gzip.open(pcode, 'rt'):
        if line[0] == 'B':
            _, a, b = line.split(); ranges.append((int(a, 16), int(b, 16)))
        elif line[0] == 'F':
            entries.add(int(line.split()[1], 16))
    ranges.sort()
    merged = []
    for a, b in ranges:   # blocks overlap (functions share code): merge into disjoint intervals
        if merged and a <= merged[-1][1]: merged[-1][1] = max(merged[-1][1], b)
        else: merged.append([a, b])
    ranges = merged
    starts = [r[0] for r in ranges]
    def covered(a):
        i = bisect.bisect_right(starts, a) - 1
        return i >= 0 and ranges[i][0] <= a < ranges[i][1]
    found = set()
    for s in pe.sections:
        if s.Name.startswith(b'.text'): continue
        off, n = s.VirtualAddress, s.Misc_VirtualSize
        for k in range(off, min(off + n, len(img)) - 3, 4):
            v = struct.unpack_from('<I', img, k)[0]
            if lo <= v < hi and v not in entries and not covered(v) and img[v - base] not in (0x00, 0xCC):
                found.add(v)
    # immediates in code: push imm32, mov reg, imm32, mov r/m32, imm32 (common forms)
    t0, t1 = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
    def imm_ok(k):
        b1 = img[k - 1]
        if b1 == 0x68 or 0xB8 <= b1 <= 0xBF: return True
        if img[k - 2] == 0xC7 and (img[k - 1] >> 6) == 0 and (img[k - 1] & 7) not in (4, 5): return True
        if img[k - 3] == 0xC7 and (img[k - 2] >> 6) == 1 and (img[k - 2] & 7) != 4: return True
        if img[k - 4] == 0xC7 and img[k - 3] == 0x44 and img[k - 2] == 0x24: return True
        if img[k - 6] == 0xC7 and (img[k - 5] >> 6) == 2 and (img[k - 5] & 7) != 4: return True
        if img[k - 6] == 0xC7 and img[k - 5] == 0x05: return True
        return False
    ncode = 0
    for k in range(t0 + 6, min(t1, len(img)) - 3):
        v = struct.unpack_from('<I', img, k)[0]
        if not (lo <= v < hi) or v in entries or img[v - base] in (0x00, 0xCC) or not covered(base + k) or not imm_ok(k):
            continue
        # a pushed address that starts right after a function boundary is an entry even if Ghidra
        # folded it into a neighbouring function's body
        boundary = img[k - 1] == 0x68 and (img[v - base - 1] in (0xC3, 0x90, 0xCC) or img[v - base - 3] == 0xC2)
        if not covered(v) or boundary:
            found.add(v); ncode += 1
    print(f'{ncode} code-immediate references')
    keep = []
    if existing:
        keep = [l.rstrip('\n') for l in open(existing) if l.strip()]
    have = {int(l.split()[1], 16) for l in keep if l.startswith('N ')}
    new = sorted(found - have)
    open(out, 'w').write('\n'.join(keep + [f'N {a:x}' for a in new]) + '\n')
    print(f'{len(found)} data-referenced code addresses outside known functions; {len(new)} added')

if __name__ == '__main__':
    main(*sys.argv[1:])
