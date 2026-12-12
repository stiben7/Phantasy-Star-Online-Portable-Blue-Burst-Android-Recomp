# Start an exe, wait, dump its image memory (0x400000..end) and module list, then kill it.
import ctypes, ctypes.wintypes as W, subprocess, sys, time, os
exe, out, wait = sys.argv[1], sys.argv[2], float(sys.argv[3])
k = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi')
p = subprocess.Popen([exe], cwd=os.path.dirname(exe))
snaps = []
t0 = time.time()
h = k.OpenProcess(0x0410 | 0x0008 | 0x0020 | 0x0001, False, p.pid)
def dump(tag):
    base, size = 0x400000, 0xb62000 - 0x400000
    buf = ctypes.create_string_buffer(size); got = ctypes.c_size_t()
    # read page by page so unreadable pages don't fail the whole read
    data = bytearray(size)
    for off in range(0, size, 0x1000):
        if k.ReadProcessMemory(h, ctypes.c_void_p(base+off), ctypes.byref(buf, off), 0x1000, ctypes.byref(got)):
            data[off:off+0x1000] = buf.raw[off:off+0x1000]
    open(f"{out}_{tag}.bin", "wb").write(data)
    # thread contexts: just list modules
    mods = (W.HMODULE*1024)(); need = W.DWORD()
    psapi.EnumProcessModules(h, mods, ctypes.sizeof(mods), ctypes.byref(need))
    names = []
    for m in mods[:need.value//ctypes.sizeof(W.HMODULE)]:
        nb = ctypes.create_unicode_buffer(260); psapi.GetModuleBaseNameW(h, W.HMODULE(m), nb, 260)
        names.append(f"{m or 0:08x} {nb.value}")
    open(f"{out}_{tag}_modules.txt", "w").write("\n".join(names))
for tag in ("a", "b"):
    time.sleep(wait/2)
    if p.poll() is not None: print("exited early code", p.returncode); break
    dump(tag); print("dumped", tag, round(time.time()-t0,1))
if p.poll() is None: p.kill()
print("exit", p.wait())
