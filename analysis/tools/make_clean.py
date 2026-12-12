# Build PsoBB_clean.exe: restore stolen OEP bytes, point entry at the real CRT start,
# and replace Ephinea hostnames with 127.0.0.1.
import pefile, sys
src, dst = sys.argv[1], sys.argv[2]
p = pefile.PE(src); base = p.OPTIONAL_HEADER.ImageBase
OEP = 0x85ab3c
assert p.get_data(OEP-base, 7) == b'\0'*7, p.get_data(OEP-base, 7).hex()
p.set_bytes_at_rva(OEP-base, bytes.fromhex('6a6068108099 00'.replace(' ','')))
p.OPTIONAL_HEADER.AddressOfEntryPoint = OEP-base
n = 0
for va in (0x96eb0c, 0x96eb24, 0x96eb50, 0x96eb6c, 0x96eb88):
    s = p.get_data(va-base, 22)
    assert s.startswith(b'ephinea1.pioneer2.net'), s
    p.set_bytes_at_rva(va-base, b'localhost'.ljust(21, b'\0')); n += 1
# run in background: WM_ACTIVATE inactive -> skip pause/WaitForSingleObject(INFINITE)
assert p.get_data(0x82c583-base, 2) == b'\x75\x56'
p.set_bytes_at_rva(0x82c583-base, b'\xeb\x56')
# GameGuard: constructor returns 0 without creating the object; every GG call checks the null pointer
assert p.get_data(0x8c0bf0-base, 5) == bytes.fromhex('a128aaae00')
p.set_bytes_at_rva(0x8c0bf0-base, bytes.fromhex('31c0c3'))
# Ephinea's hi-res font f256_hyouji.prs inflates to 0x960400; stock buffer is 0x100000 (FUN_0081a93c)
assert p.get_data(0x81a964-base, 5) == bytes.fromhex('6800001000')
p.set_bytes_at_rva(0x81a965-base, (0xa00000).to_bytes(4, 'little'))
# Default-region patch host is "" at 0x96eba4 (followed by "ephinea.dll", only used by the skipped .pseudo stub)
assert p.get_data(0x96eba4-base, 12) == b'\0ephinea.dll'
p.set_bytes_at_rva(0x96eba4-base, b'localhost\0\0\0')
# Force windowed mode (WINDOW_MODE registry flag at 0xa46c72): avoids fullscreen alt-tab device loss
assert p.get_data(0x482e20-base, 10) == bytes.fromhex('c705726ca40000000000')
p.set_bytes_at_rva(0x482e26-base, b'\x01')
assert p.get_data(0x482aa0-base, 6) == bytes.fromhex('a1726ca400c3')
p.set_bytes_at_rva(0x482aa0-base, bytes.fromhex('b801000000c3'))
p.write(dst); print('ok, hostnames patched:', n)
