# Replace Ephinea's loose free-play scripts (which use Ephinea-only opcodes F962+) in a test data
# folder with the stock copies from data.gsl. Originals are kept as <name>.ephinea.
import struct, sys, os, shutil
data = sys.argv[1]
names = ['map_city02_on_j.bin', 'map_city_on_j.bin', 'map_labo_on_j.bin', 'map_labo_on_j_u.bin']
g = open(os.path.join(data, 'data.gsl'), 'rb').read()
ents = {}
for i in range(0, 0x30 * 400, 0x30):
    n = g[i:i + 0x20].split(b'\0')[0]
    if not n: break
    off, sz = struct.unpack_from('<II', g, i + 0x20); ents[n.decode('latin1')] = (off * 0x800, sz)
for n in names:
    p = os.path.join(data, n); bak = p + '.ephinea'
    if not os.path.exists(bak): shutil.copy2(p, bak)
    off, sz = ents[n]; open(p, 'wb').write(g[off:off + sz]); print('stock', n, sz)
