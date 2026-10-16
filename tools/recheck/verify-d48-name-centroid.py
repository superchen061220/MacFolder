# D48 精测：形变末帧 vs 静止展开态的**文字质心**偏移（亚像素分辨率）。
#
# 为什么用质心而不是 bbox：bbox 的分辨率是 1px，而修好之后的真实残差在 0.3px 量级
#   （末个形变帧的 t=0.997，本来就没到端点）—— 用 bbox 会把它读成"差 1px"，分不清
#   "修好了"与"还差一点"。质心能把 3~5px 的真实缺陷与 0.3px 的亚像素残差分开。
#
# 用法：& $py -X utf8 tools/recheck/verify-d48-name-centroid.py <帧目录> <末形变帧> <静止帧>
import os
import sys

from PIL import Image


def centroids(path, cells, band):
    im = Image.open(path).convert("RGBA")
    px = im.load()
    out = []
    for (cl, ct, cr, cb) in cells:
        sx = sy = n = 0
        for y in range(ct + band, min(cb, im.size[1])):
            for x in range(cl, min(cr, im.size[0])):
                R, G, B, A = px[x, y]
                if A > 128 and R >= 235 and G >= 235 and B >= 235:
                    sx += x; sy += y; n += 1
        out.append((sx / n, sy / n, n) if n else (None, None, 0))
    return out


def main():
    d, last, stat = sys.argv[1], sys.argv[2], sys.argv[3]
    cells = []
    for row in range(3):
        for col in range(3):
            cl, ct = 10 + col * 85, 10 + row * 85
            cells.append((cl, ct, cl + 85, ct + 85))
    a = centroids(os.path.join(d, last), cells, 61)
    b = centroids(os.path.join(d, stat), cells, 61)
    print("=== 文字质心偏移：末形变帧 %s  −  静止 %s ===" % (last, stat))
    worst = 0.0
    for i, ((ax, ay, an), (bx, by, bn)) in enumerate(zip(a, b)):
        if ax is None or bx is None:
            print("  格%d 无文字" % i); continue
        dx, dy = ax - bx, ay - by
        m = max(abs(dx), abs(dy))
        if m > worst: worst = m
        print("  格%d  dx=%+.3f  dy=%+.3f  (n=%d/%d)" % (i, dx, dy, an, bn))
    print()
    print("最大质心偏移 = %.3f px" % worst)
    print("=> %s" % ("端点已对齐（亚像素）" if worst <= 0.6 else "**端点未对齐**（可见跳动）"))
    return 0 if worst <= 0.6 else 2


sys.exit(main())
