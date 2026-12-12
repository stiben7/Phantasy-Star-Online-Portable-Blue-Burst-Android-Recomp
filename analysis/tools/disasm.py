import sys, pefile, capstone
p = pefile.PE(sys.argv[1]); base = p.OPTIONAL_HEADER.ImageBase
va = int(sys.argv[2], 16); n = int(sys.argv[3], 16)
data = p.get_memory_mapped_image()[va-base: va-base+n]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for i in md.disasm(data, va):
    print(f"{i.address:08x}  {i.bytes.hex():<20} {i.mnemonic} {i.op_str}")
