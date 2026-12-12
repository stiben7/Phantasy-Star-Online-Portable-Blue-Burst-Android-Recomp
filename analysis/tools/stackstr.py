import ctypes, sys, re
pid, esp = int(sys.argv[1]), int(sys.argv[2],16)
k = ctypes.WinDLL('kernel32'); h = k.OpenProcess(0x0410, False, pid)
buf = ctypes.create_string_buffer(0x8000); got = ctypes.c_size_t()
k.ReadProcessMemory(h, ctypes.c_void_p(esp), buf, 0x8000, ctypes.byref(got)); d = buf.raw[:got.value]
for m in re.finditer(rb'(?:[\x20-\x7e]\x00){6,}', d): print('U', hex(esp+m.start()), m.group().decode('utf-16le'))
for m in re.finditer(rb'[\x20-\x7e]{8,}', d): print('A', hex(esp+m.start()), m.group().decode())
