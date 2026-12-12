"""Generate runtime/win32_sigs.inc from Ghidra's import signatures (analysis/out/imports_sig.tsv).
Each line: SIG("DLL!Name", stdcall_arg_count) ; cdecl imports get -1 (caller pops)."""
import sys
FIX = {'Direct3DCreate8': 1, 'DirectInput8Create': 5, 'DirectSoundCreate': 3, 'WSASend': 7}
out = []
for line in open(sys.argv[1]):
    dll, name, conv, n, sig, refs = line.rstrip('\n').split('\t')
    n = FIX.get(name, int(n))
    if conv == '__cdecl': n = -1
    out.append(f'SIG("{dll.upper()}!{name}", {n}) /* {sig} */')
open(sys.argv[2], 'w', newline='\n').write('\n'.join(sorted(out)) + '\n')
print(len(out), 'signatures')
