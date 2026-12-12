# Linear-sweep instructions inside Ghidra-known functions and count mnemonic classes.
import pefile, capstone, collections, csv, sys
p = pefile.PE('out/PsoBB_clean.exe'); img = p.get_memory_mapped_image(); base = 0x400000
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.detail = True
funcs = [(int(r['entry'],16), int(r['size'])) for r in csv.DictReader(open(sys.argv[1]), delimiter='\t')]
cnt = collections.Counter(); groups = collections.Counter(); total = 0
for ea, sz in funcs:
    if not (0x401000 <= ea < 0x8cc000) or sz <= 0: continue
    for i in md.disasm(img[ea-base:ea-base+sz], ea):
        total += 1; cnt[i.mnemonic] += 1
        for g in i.groups: groups[i.group_name(g)] += 1
        if i.mnemonic.startswith('f'): groups['x87'] += 1
print('instructions', total, 'distinct mnemonics', len(cnt))
for g in ('x87','sse1','sse2','sse3','mmx','3dnow','fpu'): print(g, groups.get(g, 0))
print('top 60:', ', '.join(f"{m}:{c}" for m,c in cnt.most_common(60)))
odd = [m for m in cnt if m in ('cpuid','rdtsc','int','int3','in','out','lock','cmpxchg','xadd','fsave','frstor','fldenv','fnstenv','emms','femms','sysenter','iretd','hlt','cli','sti')]
print('special:', {m: cnt[m] for m in odd})
print('sse/mmx mnemonics:', {m:c for m,c in cnt.items() if m.endswith(('ps','pd','ss','sd')) or m.startswith(('p','movq','movd'))  and m not in ('push','pop','pushal','popal','pushfd','popfd','pause')})
