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
    # ⚠ D45 起帧数**不再是 60**（取消锁帧后帧数 = 时长 ÷ 刷新周期，且随负载浮动）。
    #   故此脚本**按文件名自动取"形变路径的最后一帧"**，不再硬编码 p057/p058
    #   （硬编码会在帧数变化时误报"帧不足"，而那会被误读成"画面坏了"）。
    coll = sorted(f for f in os.listdir(d)
                  if f.startswith("collapse-p") and f.endswith(".png"))
    names = []
    if len(coll) >= 2:
        names.append((coll[-2], "形变路径倒数第二帧"))
        names.append((coll[-1], "形变路径**末帧**"))
    names.append(("expand-01-收起态.png", "收起态（基准）"))
    out = []
    for nm, lb in names:
        p = os.path.join(d, nm)
        if not os.path.exists(p):
            continue
        b = opaque_bbox(Image.open(p))
        if b:
            out.append((lb + " " + nm, b))
    if len(out) < 2:
        print("帧不足：只找到 %d 个可比对帧（collapse 帧 %d 个）" % (len(out), len(coll)))
        return 2
    base = out[-1][1]
    print("%-40s %-28s %-10s" % ("frame", "opaque bbox", "像素"))
    for lb, b in out:
        print("%-40s (%3d,%3d)-(%3d,%3d) %2dx%-3d %d"
              % (lb, b[0], b[1], b[2], b[3], b[2] - b[0] + 1, b[3] - b[1] + 1, b[4]))
    print()
    a = out[-2][1]
    print("%s vs 基准（收起态）：" % out[-2][0])
    print("  左差=%+d 上差=%+d 右差=%+d 下差=%+d"
          % (a[0] - base[0], a[1] - base[1], a[2] - base[2], a[3] - base[3]))
    print("  尺寸 %dx%d vs %dx%d" % (a[2] - a[0] + 1, a[3] - a[1] + 1,
                                     base[2] - base[0] + 1, base[3] - base[1] + 1))
    print("  像素 %d vs %d (差 %+d)" % (a[4], base[4], a[4] - base[4]))
    ok = (a[0] == base[0] and a[1] == base[1] and a[2] == base[2] and a[3] == base[3])
    print()
    print("  => %s" % ("终点保真成立（四边逐值相同）" if ok else "**终点未收敛**"))
    return 0 if ok else 2


sys.exit(main())
