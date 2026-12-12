import gzip, sys, pefile, capstone
import os
pe=pefile.PE(os.environ.get('PSOBB_EXE', 'game/PsoBB.exe'),fast_load=True)   # the patched game exe
d=pe.__data__; off=lambda va: pe.get_offset_from_rva(va-0x400000)
md=capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
bad=[]; gapf=set(); n=0; fn=None; body=[]; cov=set()
def check():
    if fn is not None and sum(b-a for a,b in body)!=len(cov): gapf.add(fn)
for line in gzip.open(sys.argv[1],'rt'):
    t=line[:2]
    if t=='F ': check(); fn=line.split()[1]; body=[]; cov=set()
    elif t=='B ': a,b=line.split()[1:3]; body.append((int(a,16),int(b,16)))
    elif t=='I ':
        a,l=line.split()[1:3]; a=int(a,16); l=int(l); n+=1; cov.update(range(a,a+l))
        if 0x401000<=a<0x8F8000:
            ins=next(md.disasm(d[off(a):off(a)+16],a),None)
            if ins is None or ins.size!=l: bad.append((fn,hex(a)))
check()
print(sys.argv[1],'instructions',n,'mismatches',len(bad),bad[:6],'gap functions',len(gapf))
open(sys.argv[1]+'.gaps','w').write('\n'.join(sorted(gapf)))
