# 量"内容尺寸"逐帧曲线，定位用户报的「到一个大小后立刻变成一格大小、中间无过程」。
#
# 与 verify-d41-envelope.py 的分工：
#   那支量"包络底"（名称参与与否）；本支量**内容整体的宽高**，用来找"尺寸阶跃"。
#
# 判据：对每帧取"内容像素"（图标有色 + 文字白）的包围盒，报 w/h/中心，
#   并算相邻帧的**尺寸变化率**。正常收缩时该变化应平滑；若某帧出现 2~3 倍于邻帧的跳变，
#   就是用户说的"到一个大小后立刻变成一格大小"。
#
# 用法：& $py -X utf8 tools/recheck/verify-d43-content-size.py <帧目录> <前缀>
import os
import sys

from PIL import Image


def content_bbox(im):
    px = im.convert("RGBA").load()
    w, h = im.size
    l, t, r, b = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            rr, gg, bb, aa = px[x, y]
            if aa <= 40:
                continue
            sat = max(rr, gg, bb) - min(rr, gg, bb)
            if sat > 60 or (rr >= 240 and gg >= 240 and bb >= 240):
                if x < l:
                    l = x
                if y < t:
                    t = y
                if x > r:
                    r = x
                if y > b:
                    b = y
    if r < l:
        return None
    return (l, t, r, b)


def main():
    if len(sys.argv) < 3:
        print("用法: verify-d43-content-size.py <帧目录> <前缀>")
        return 2
    d, prefix = sys.argv[1], sys.argv[2]
    fs = sorted([f for f in os.listdir(d) if f.startswith(prefix) and f.endswith(".png")],
                key=lambda f: int("".join(c for c in f if c.isdigit()) or 0))
    if not fs:
        print("没找到 %s*.png" % prefix)
        return 2
    print("%-16s %-9s %-11s %-11s %-11s %s" %
          ("frame", "canvas", "内容 w x h", "左/上", "中心", "相邻帧Δw Δh"))
    prev = None
    rows = []
    for f in fs:
        im = Image.open(os.path.join(d, f))
        bb = content_bbox(im)
        if bb is None:
            print("%-16s %-9s (量不到内容)" % (f, "%dx%d" % im.size))
            continue
        cw, ch = bb[2] - bb[0] + 1, bb[3] - bb[1] + 1
        cx, cy = (bb[0] + bb[2]) / 2.0, (bb[1] + bb[3]) / 2.0
        dw = dh = 0
        if prev is not None:
            dw = cw - prev[0]
            dh = ch - prev[1]
        print("%-16s %-9s %-11s %-11s %-11s %+5d %+5d" %
              (f, "%dx%d" % im.size, "%dx%d" % (cw, ch),
               "%d/%d" % (bb[0], bb[1]), "%.0f,%.0f" % (cx, cy), dw, dh))
        rows.append((f, cw, ch, dw, dh))
        prev = (cw, ch)
    print()
    if rows:
        mx = max(rows, key=lambda r: abs(r[3]))
        print("内容宽**最大单帧变化** = %+d px @ %s" % (mx[3], mx[0]))
        mh = max(rows, key=lambda r: abs(r[4]))
        print("内容高**最大单帧变化** = %+d px @ %s" % (mh[4], mh[0]))
        # 中位数作为"正常每帧变化"的参照
        dws = sorted(abs(r[3]) for r in rows[1:])
        med = dws[len(dws) // 2] if dws else 0
        print("每帧 |Δw| 中位数 = %d px  ⇒ 比值 %.1fx" % (med, (abs(mx[3]) / med) if med else 0))
    return 0


sys.exit(main())
