# Minimal Win32 debugger: launch a 32-bit exe, log file opens (CreateFileA breakpoint is overkill,
# so we just catch exceptions), and on an access violation print registers + image return
# addresses on the stack, then kill the process.
import ctypes, ctypes.wintypes as W, struct, sys, os

exe = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 else "crash.txt"
k = ctypes.WinDLL("kernel32", use_last_error=True)

class STARTUPINFO(ctypes.Structure):
    _fields_ = [("cb", W.DWORD), ("r", W.LPWSTR), ("d", W.LPWSTR), ("t", W.LPWSTR), ("x", W.DWORD * 8),
                ("f", W.DWORD), ("sw", W.WORD), ("cb2", W.WORD), ("r2", ctypes.c_void_p),
                ("hi", W.HANDLE), ("ho", W.HANDLE), ("he", W.HANDLE)]
class PI(ctypes.Structure):
    _fields_ = [("hp", W.HANDLE), ("ht", W.HANDLE), ("pid", W.DWORD), ("tid", W.DWORD)]
class EXREC(ctypes.Structure):
    _fields_ = [("code", W.DWORD), ("flags", W.DWORD), ("rec", ctypes.c_void_p), ("addr", ctypes.c_void_p),
                ("n", W.DWORD), ("info", ctypes.c_size_t * 15)]
class DEBUG_EVENT(ctypes.Structure):
    _fields_ = [("code", W.DWORD), ("pid", W.DWORD), ("tid", W.DWORD), ("_pad", W.DWORD),
                ("u", ctypes.c_byte * 160)]
class WOW64_CONTEXT(ctypes.Structure):
    _fields_ = [("ContextFlags", W.DWORD), ("Dr", W.DWORD * 6), ("FloatSave", ctypes.c_byte * 112),
                ("SegGs", W.DWORD), ("SegFs", W.DWORD), ("SegEs", W.DWORD), ("SegDs", W.DWORD),
                ("Edi", W.DWORD), ("Esi", W.DWORD), ("Ebx", W.DWORD), ("Edx", W.DWORD), ("Ecx", W.DWORD), ("Eax", W.DWORD),
                ("Ebp", W.DWORD), ("Eip", W.DWORD), ("SegCs", W.DWORD), ("EFlags", W.DWORD), ("Esp", W.DWORD), ("SegSs", W.DWORD),
                ("Ext", ctypes.c_byte * 512)]

si = STARTUPINFO(); si.cb = ctypes.sizeof(si); pi = PI()
DEBUG_ONLY_THIS_PROCESS = 2
if not k.CreateProcessW(exe, None, None, None, False, DEBUG_ONLY_THIS_PROCESS, None, os.path.dirname(exe), ctypes.byref(si), ctypes.byref(pi)):
    sys.exit(f"CreateProcess failed {ctypes.get_last_error()}")
print("started pid", pi.pid)

def rd(addr, n):
    buf = ctypes.create_string_buffer(n); got = ctypes.c_size_t()
    k.ReadProcessMemory(pi.hp, ctypes.c_void_p(addr), buf, n, ctypes.byref(got)); return buf.raw[:got.value]

seen_first = 0
log = []
ev = DEBUG_EVENT()
while True:
    if not k.WaitForDebugEvent(ctypes.byref(ev), 0xFFFFFFFF): break
    cont = 0x00010002  # DBG_CONTINUE
    if ev.code == 1:  # EXCEPTION_DEBUG_EVENT
        rec = EXREC.from_buffer_copy(bytes(ev.u)[:ctypes.sizeof(EXREC)])
        first = struct.unpack_from("<I", bytes(ev.u), ctypes.sizeof(EXREC))[0]
        code = rec.code
        if code in (0x80000003, 0x4000001F):  # breakpoints (incl. WOW64 initial)
            pass
        elif not first:
            ht = k.OpenThread(0x1FFFFF, False, ev.tid)
            c = WOW64_CONTEXT(); c.ContextFlags = 0x10007; k.Wow64GetThreadContext(ht, ctypes.byref(c))
            lines = [f"exception {code:08x} first={first} at {rec.addr or 0:08x} info={[hex(x) for x in rec.info[:2]]}",
                     f"eax {c.Eax:08x} ebx {c.Ebx:08x} ecx {c.Ecx:08x} edx {c.Edx:08x} esi {c.Esi:08x} edi {c.Edi:08x} ebp {c.Ebp:08x} esp {c.Esp:08x}"]
            stk = rd(c.Esp, 0x1000)
            words = struct.unpack("<%dI" % (len(stk) // 4), stk[: len(stk) // 4 * 4])
            lines.append("stack args: " + " ".join("%08x" % w for w in words[:16]))
            lines.append("image rets: " + " ".join("%08x" % w for w in words if 0x401000 <= w < 0x8cc000)[:900])
            for reg in ("Esi", "Edi", "Ebx", "Ebp"):
                v = getattr(c, reg); s = rd(v, 64)
                if s: lines.append(f"[{reg}] {s[:64].hex()}")
            text = "\n".join(lines); print(text); log.append(text)
            if code == 0xC0000005:
                k.TerminateProcess(pi.hp, 1)
            cont = 0x80010001  # DBG_EXCEPTION_NOT_HANDLED
        else:
            if seen_first < 50: print(f"first-chance {code:08x} at {rec.addr or 0:08x}")
            seen_first += 1
            cont = 0x80010001
    elif ev.code == 5:  # EXIT_PROCESS
        print("process exited"); break
    k.ContinueDebugEvent(ev.pid, ev.tid, cont)
open(out, "w").write("\n\n".join(log))
print("wrote", out)
