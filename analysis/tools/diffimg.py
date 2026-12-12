import sys, pefile
p = pefile.PE(sys.argv[1]); img = p.get_memory_mapped_image()
d = open(sys.argv[2],'rb').read()
base=0x400000
for s in p.sections:
    va, sz = s.VirtualAddress, s.Misc_VirtualSize
    a, b = img[va:va+sz], d[va:va+sz]
    diff = sum(1 for i in range(0, sz, 16) if a[i:i+16] != b[i:i+16])
    zero = b.count(0)/max(sz,1)
    print(f"{s.Name.rstrip(b'\0').decode():8} {base+va:08x} size {sz:08x} changed16B {diff:7d} zero% {zero*100:5.1f}")
