# A 方案（让形变路径的终点 == 收起态画面）—— **改码前**的逐项差异量化。
#
# 用户报：「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，中间无过程」。
# 复现（收起逐帧）：p057 内容 49x46 → p058 内容 62x83（**+37px 单帧**，画布都是 95x95）。
#
# 上一轮我跑偏的原因：我假设"图标/容器没收敛"，但实测 p057 的图标带与收起态**逐值相同**。
# 所以本脚本先把"到底差在哪"量清楚，再决定改什么。逐项比：
#   A. 不透明像素包围盒（= 容器的足迹）
#   B. 图标（高饱和）列带/行带 —— 位置与尺寸
#   C. 白字（标签）像素数
#   D. 图标簇中心
#
# 用法：& $py -X utf8 tools/recheck/verify-d44-endpoint-diff.py <帧目录>
import os
import sys

from PIL import Image


def bands(im, kind):
    """kind: 'opaque' | 'icon' | 'white'"""
    px = im.convert("RGBA").load()
    w, h = im.size
    pts = []
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if kind == "opaque":
                ok = a > 20
            elif kind == "icon":
                ok = a > 60 and (max(r, g, b) - min(r, g, b)) > 60
            else:
                ok = a > 200 and r >= 248 and g >= 248 and b >= 248
            if ok:
                pts.append((x, y))
    if not pts:
        return None
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return (min(xs), min(ys), max(xs), max(ys), len(pts))


def row_col_bands(im, kind, thr=3):
    px = im.convert("RGBA").load()
    w, h = im.size
    col = [0] * w
    row = [0] * h
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            ok = (a > 60 and (max(r, g, b) - min(r, g, b)) > 60) if kind == "icon" else (a > 200 and r >= 248 and g >= 248 and b >= 248)
            if ok:
                col[x] += 1
                row[y] += 1

    def spans(arr):
        out = []
        st = -1
        for i, v in enumerate(arr):
            if v >= thr and st < 0:
                st = i
            elif v < thr and st >= 0:
                out.append((st, i - 1))
                st = -1
        if st >= 0:
            out.append((st, len(arr) - 1))
        return out

    return spans(col), spans(row)


def main():
    d = sys.argv[1]
    names = ["collapse-p057.png", "collapse-p058.png", "expand-01-收起态.png"]
    labels = {"collapse-p057.png": "p057 形变路径终点",
              "collapse-p058.png": "p058 静止态首帧",
              "expand-01-收起态.png": "收起态（基准）"}
    print("=== 逐项差异（A 方案要消掉的就是 p057 与基准的差）===")
    print()
    for kind in ("opaque", "icon", "white"):
        print("--- %s ---" % kind)
        base = None
        for nm in names:
            p = os.path.join(d, nm)
            if not os.path.exists(p):
                continue
            im = Image.open(p)
            b = bands(im, kind)
            if b is None:
                print("  %-20s 无" % labels[nm])
                continue
            if nm == "expand-01-收起态.png":
                base = b
            cb, rb = row_col_bands(im, kind)
            print("  %-20s bbox=(%d,%d)-(%d,%d) %dx%d  n=%-6d 列带=%s 行带=%s"
                  % (labels[nm], b[0], b[1], b[2], b[3], b[2] - b[0] + 1, b[3] - b[1] + 1,
                     b[4], cb, rb))
        if base:
            print("  ⇒ 基准（收起态）：bbox=%dx%d n=%d" % (base[2] - base[0] + 1, base[3] - base[1] + 1, base[4]))
        print()
    return 0


sys.exit(main())
