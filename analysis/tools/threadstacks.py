# Print EIP + image return addresses on the stack for each thread of a WOW64 process.
import ctypes, ctypes.wintypes as W, sys, struct, subprocess
pid = int(sys.argv[1])
k = ctypes.WinDLL('kernel32', use_last_error=True)
class WOW64_CONTEXT(ctypes.Structure):
    _fields_ = [('ContextFlags', W.DWORD), ('Dr', W.DWORD*6), ('FloatSave', ctypes.c_byte*112),
                ('SegGs', W.DWORD), ('SegFs', W.DWORD), ('SegEs', W.DWORD), ('SegDs', W.DWORD),
                ('Edi', W.DWORD), ('Esi', W.DWORD), ('Ebx', W.DWORD), ('Edx', W.DWORD), ('Ecx', W.DWORD), ('Eax', W.DWORD),
                ('Ebp', W.DWORD), ('Eip', W.DWORD), ('SegCs', W.DWORD), ('EFlags', W.DWORD), ('Esp', W.DWORD), ('SegSs', W.DWORD),
                ('Ext', ctypes.c_byte*512)]
hp = k.OpenProcess(0x1F0FFF, False, pid)
class TE(ctypes.Structure):
    _fields_ = [('dwSize', W.DWORD), ('cntUsage', W.DWORD), ('th32ThreadID', W.DWORD), ('th32OwnerProcessID', W.DWORD),
                ('tpBasePri', W.LONG), ('tpDeltaPri', W.LONG), ('dwFlags', W.DWORD)]
snap = k.CreateToolhelp32Snapshot(4, 0); te = TE(); te.dwSize = ctypes.sizeof(TE)
ok = k.Thread32First(snap, ctypes.byref(te))
while ok:
    if te.th32OwnerProcessID == pid:
        ht = k.OpenThread(0x1FFFFF, False, te.th32ThreadID)
        k.SuspendThread(ht)
        c = WOW64_CONTEXT(); c.ContextFlags = 0x10007
        if k.Wow64GetThreadContext(ht, ctypes.byref(c)):
            buf = ctypes.create_string_buffer(0x4000); got = ctypes.c_size_t()
            k.ReadProcessMemory(hp, ctypes.c_void_p(c.Esp), buf, 0x4000, ctypes.byref(got))
            rets = [v for v in struct.unpack('<%dI' % (got.value//4), buf.raw[:got.value - got.value % 4]) if 0x401000 <= v < 0x8cc000]
            print(f"tid {te.th32ThreadID} eip {c.Eip:08x} esp {c.Esp:08x} img-rets {' '.join('%08x'%v for v in rets[:40])}")
        k.ResumeThread(ht); k.CloseHandle(ht)
    ok = k.Thread32Next(snap, ctypes.byref(te))
