# PRS (Sega LZ77) decompressor
def prs_decompress(src):
    out = bytearray(); pos = 0; bits = 0; n = 0
    def bit():
        nonlocal pos, bits, n
        if n == 0: bits = src[pos]; pos += 1; n = 8
        b = bits & 1; bits >>= 1; n -= 1; return b
    while True:
        if bit():
            out.append(src[pos]); pos += 1; continue
        if bit():
            v = src[pos] | src[pos+1] << 8; pos += 2
            if v == 0: break
            off = (v >> 3) - 0x2000; size = v & 7
            if size == 0: size = src[pos] + 1; pos += 1
            else: size += 2
        else:
            size = (bit() << 1 | bit()) + 2
            off = src[pos] - 0x100; pos += 1
        for _ in range(size): out.append(out[off])
    return bytes(out)
if __name__ == '__main__':
    import sys
    for f in sys.argv[1:]: print(f, hex(len(prs_decompress(open(f,'rb').read()))))
