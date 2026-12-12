"""Write the exe's image as mapped at ImageBase (input for scripts/SyncBytes.java).
usage: dump_image.py exe out.bin"""
import sys, pefile
p = pefile.PE(sys.argv[1])
open(sys.argv[2], 'wb').write(p.get_memory_mapped_image())
