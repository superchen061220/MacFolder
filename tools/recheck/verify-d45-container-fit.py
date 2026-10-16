# D43 收尾量化：容器足迹与静态收起态逐项差多少（半径/位置/尺寸）。
# 目标：让形变终点 == 静态收起态（A 方案）。
#
# 用法：& $py -X utf8 tools/recheck/verify-d45-container-fit.py <帧目录>
import os
import sys

from PIL import Image


def opaque_bbox(im, thr=20):
    px = im.convert("RGBA").load()
    w, h = im.size
    l, t, r, b = w, h, -1, -1
    n = 0
    for y in range(h):
        for x in range(w):
            if px[x, y][3] > thr:
                n += 1
                l = min(l, x)
                t = min(t, y)
                r = max(r, x)
                b = max(b, y)
    if r < l:
        return None
    return (l, t, r, b, n)


def main():
    d = sys.argv[1]
    names = [("collapse-p057.png", "p057 形变终点"), ("collapse-p058.png", "p058 静止首帧"),
             ("expand-01-收起态.png", "收起态（基准）")]
    out = []
    for nm, lb in names:
        p = os.path.join(d, nm)
        if not os.path.exists(p):
            continue
        b = opaque_bbox(Image.open(p))
        if b:
            out.append((lb, b))
    if len(out) < 2:
        print("帧不足")
        return 2
    base = out[-1][1]
    print("%-16s %-28s %-10s" % ("frame", "opaque bbox", "像素"))
    for lb, b in out:
        print("%-16s (%3d,%3d)-(%3d,%3d) %2dx%-3d %d"
              % (lb, b[0], b[1], b[2], b[3], b[2] - b[0] + 1, b[3] - b[1] + 1, b[4]))
    print()
    a = out[0][1]
    print("p057 vs 基准：")
    print("  左差=%+d 上差=%+d 右差=%+d 下差=%+d"
          % (a[0] - base[0], a[1] - base[1], a[2] - base[2], a[3] - base[3]))
    print("  尺寸 %dx%d vs %dx%d" % (a[2] - a[0] + 1, a[3] - a[1] + 1,
                                     base[2] - base[0] + 1, base[3] - base[1] + 1))
    print("  像素 %d vs %d (差 %+d)" % (a[4], base[4], a[4] - base[4]))
    return 0


sys.exit(main())
