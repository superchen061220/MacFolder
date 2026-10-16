# D37：逐帧量"内容包络的四边留白"，定位"过程中下方间距大"发生在哪一段。
#
# 为什么必须逐帧（此前判据的盲区）：
#   D36 的断言只验**静止终态**（四边留白在展开完成时相等），因此**完全覆盖不到**
#   用户在动画过程中看到的"下方间距大"。本脚本补上**过程**这一维。
#
# 判据（同一帧像素，自洽）：
#   外框 = 不透明像素(alpha>20)的包围盒
#   内容 = 高频"图标"(高饱和) 或 "名称"(纯白) 像素的包围盒
#   四边留白 L/R/T/B = 内容包络到外框四边的距离
#   "下距过大" = B − T 显著大于 0
#
# ⚠ 量测口径（别再误报）：
#   · 图标"有色区"不等于 60px 框（日历图形右侧透明）；故**绝对差**有意义、绝对值偏大；
#   · 名称是纯白像素，抗锯齿会吃掉约 1~2px 下缘；
#   · 因此本脚本**只报数**，判定交给"趋势"：B−T 在过程中是否出现显著正值。
#
# 用法：& $py -X utf8 tools/recheck/verify-d37-namefade.py <帧目录> [前缀]
import os
import sys

from PIL import Image


def bbox(im):
    px = im.convert("RGBA").load()
    w, h = im.size
    ol, ot, orr, ob = w, h, -1, -1
    cl, ct, cr, cb = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a > 20:
                ol = min(ol, x); ot = min(ot, y); orr = max(orr, x); ob = max(ob, y)
            if a <= 60:
                continue
            if (max(r, g, b) - min(r, g, b)) > 60 or (r >= 248 and g >= 248 and b >= 248):
                cl = min(cl, x); ct = min(ct, y); cr = max(cr, x); cb = max(cb, y)
    if orr < ol or cr < cl:
        return None
    return (ol, ot, orr, ob), (cl, ct, cr, cb)


def main():
    if len(sys.argv) < 2:
        print("用法: verify-d37-namefade.py <帧目录> [前缀=namefade]")
        return 2
    d = sys.argv[1]
    prefix = sys.argv[2] if len(sys.argv) > 2 else "namefade"
    fs = [f for f in os.listdir(d) if f.startswith(prefix) and f.endswith(".png")]

    def key(f):
        digits = "".join(c for c in f if c.isdigit())
        return int(digits) if digits else 0

    fs.sort(key=key)
    if not fs:
        print("没找到 %s*.png" % prefix)
        return 2
    print("%-20s %-10s %-12s %s" % ("frame", "outer", "content", "L  R  T  B   (dLR, dTB)"))
    rows = []
    for f in fs:
        im = Image.open(os.path.join(d, f))
        r = bbox(im)
        if r is None:
            print("%-20s (量不到)" % f)
            continue
        o, c = r
        L = c[0] - o[0]
        R = o[2] - c[2]
        T = c[1] - o[1]
        B = o[3] - c[3]
        dLR, dTB = L - R, T - B
        flag = ""
        if dTB < -8:
            flag = "  <下方偏大"
        elif dTB > 8:
            flag = "  <上方偏大"
        print("%-20s %-10s %-12s %3d %3d %3d %3d  (%+4d, %+4d)%s"
              % (f, "%dx%d" % (o[2] - o[0] + 1, o[3] - o[1] + 1),
                 "%dx%d" % (c[2] - c[0] + 1, c[3] - c[1] + 1), L, R, T, B, dLR, dTB, flag))
        rows.append((f, L, R, T, B, dTB))
    print()
    worst = min(rows, key=lambda r: r[5]) if rows else None
    bad = [r for r in rows if r[5] < -8]
    print("下方偏大(>8px)的帧数 = %d / %d" % (len(bad), len(rows)))
    if worst:
        print("最差帧: %s  dTB=%+d (T=%d B=%d)" % (worst[0], worst[5], worst[3], worst[4]))
    print("dTB 序列:", " ".join("%+d" % r[5] for r in rows))
    return 0


sys.exit(main())
