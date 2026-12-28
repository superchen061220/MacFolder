# 审计用像素测量（纯标准库，不依赖 PIL）
import zlib, struct, sys, os


def readpng(p):
    d = open(p, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', p
    i = 8
    idat = b''
    w = h = bd = ct = 0
    while i < len(d):
        ln = struct.unpack('>I', d[i:i + 4])[0]
        typ = d[i + 4:i + 8]
        data = d[i + 8:i + 8 + ln]
        i += 12 + ln
        if typ == b'IHDR':
            w, h, bd, ct = struct.unpack('>IIBB', data[:10])
        elif typ == b'IDAT':
            idat += data
    raw = zlib.decompress(idat)
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    bpp = ch * bd // 8
    stride = w * bpp
    out = bytearray()
    prev = bytearray(stride)
    pos = 0
    for y in range(h):
        f = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if f == 1:
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 255
        elif f == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 255
        elif f == 3:
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 255
        elif f == 4:
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 255
        out += line
        prev = line
    return w, h, ch, bytes(out)


def px(w, ch, buf, x, y):
    o = (y * w + x) * ch
    if ch == 4:
        return buf[o + 2], buf[o + 1], buf[o], buf[o + 3]   # R,G,B,A（BGRA）
    if ch == 3:
        return buf[o + 2], buf[o + 1], buf[o], 255
    return buf[o], buf[o], buf[o], 255


def lum(c):
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def rel_lum(c):
    def f(v):
        v = v / 255.0
        return v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2])


def contrast(a, b):
    la, lb = rel_lum(a), rel_lum(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def bbox(w, h, ch, buf, athr=128):
    minx, maxx, miny, maxy = w, -1, h, -1
    n = 0
    for y in range(h):
        for x in range(w):
            if px(w, ch, buf, x, y)[3] >= athr:
                n += 1
                minx = min(minx, x)
                maxx = max(maxx, x)
                miny = min(miny, y)
                maxy = max(maxy, y)
    return n, (minx, miny, maxx, maxy)


def stats(p, label=None):
    w, h, ch, buf = readpng(p)
    n, bb = bbox(w, h, ch, buf)
    minL, maxL = 255, 0
    dark = white = 0
    for y in range(h):
        for x in range(w):
            c = px(w, ch, buf, x, y)
            if c[3] < 128:
                continue
            L = lum(c)
            minL = min(minL, L)
            maxL = max(maxL, L)
            if L < 90:
                dark += 1
            if L > 235:
                white += 1
    print('%s' % (label or os.path.basename(p)))
    print('  size=%dx%d opaquePx=%d bbox=%s Lmin=%.0f Lmax=%.0f dark(<90)=%d white(>235)=%d'
          % (w, h, n, bb, minL, maxL, dark, white))
    return w, h, ch, buf


if __name__ == '__main__':
    for p in sys.argv[1:]:
        stats(p)
