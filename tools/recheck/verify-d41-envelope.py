# D41：用**分级 alpha 阈值**量"内容包络底"，区分「真跳变」与「量测二值化假象」。
#
# 为什么需要它（我自己的判据盲区，如实记录）：
#   此前用"白字像素 > 200"当"名称是否可见"的判据 —— 那是**二值**的。
#   而名称 alpha 是**渐变**的（D41 起 0.55→0.80 平滑窗）⇒ 半透明阶段被判成"不可见"，
#   于是"包络底"看起来"跳了 26px"，但那**可能只是量测把渐变读成了台阶**。
#   判据必须分级：对同一帧量**多个 alpha 阈值**下的包络底，看它随帧是**连续变化**还是**阶跃**。
#
# 用法：& $py -X utf8 tools/recheck/verify-d41-envelope.py <帧目录> <前缀>
import os
import sys

from PIL import Image

THRESHOLDS = [8, 40, 100, 180, 240]


def envelope_bottom(im, thr):
    """在"非玻璃背景"的判据下取最下面的内容像素（图标有色 或 文字高于阈值）。

    玻璃背景是低饱和的浅灰；图标是彩色、文字是白色（可能半透明）。
    故判据 = 「饱和度明显」或「亮且不透明相关」——对文字用 alpha 加权的亮度。
    """
    px = im.convert("RGBA").load()
    w, h = im.size
    bot = -1
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a < 8:
                continue
            sat = max(r, g, b) - min(r, g, b)
            if sat > 60:
                bot = max(bot, y)
                continue
            # 文字：白字 + alpha；用 alpha 归一回白色强度
            if a >= thr and r >= 240 and g >= 240 and b >= 240:
                bot = max(bot, y)
    return bot


def main():
    if len(sys.argv) < 3:
        print("用法: verify-d41-envelope.py <帧目录> <前缀>")
        return 2
    d, prefix = sys.argv[1], sys.argv[2]
    fs = sorted([f for f in os.listdir(d) if f.startswith(prefix) and f.endswith(".png")],
                key=lambda f: int("".join(c for c in f if c.isdigit()) or 0))
    if not fs:
        print("没找到 %s*.png" % prefix)
        return 2
    hdr = "%-16s %-9s" % ("frame", "canvas")
    for t in THRESHOLDS:
        hdr += " %-6s" % ("a>=%d" % t)
    print(hdr)
    prev = {}
    jumps = {t: 0 for t in THRESHOLDS}
    series = {t: [] for t in THRESHOLDS}
    for f in fs:
        im = Image.open(os.path.join(d, f))
        w, h = im.size
        row = "%-16s %-9s" % (f, "%dx%d" % (w, h))
        for t in THRESHOLDS:
            b = envelope_bottom(im, t)
            series[t].append(b)
            row += " %-6d" % b
        print(row)
    print()
    # 相邻帧的最大阶跃（只统计"该阈值下两侧都量到"的帧）
    for t in THRESHOLDS:
        s = series[t]
        mx = 0
        mxat = -1
        for i in range(1, len(s)):
            if s[i] < 0 or s[i - 1] < 0:
                continue
            dd = abs(s[i] - s[i - 1])
            if dd > mx:
                mx = dd
                mxat = i
        print("阈值 a>=%-3d : 相邻帧包络底最大变化 = %3d px (frame %d)" % (t, mx, mxat))
    print()
    print("判读：若**低阈值**(a>=8) 的最大变化也很小 ⇒ 包络是连续的，此前的'跳变'是量测二值化假象；")
    print("      若低阈值同样出现 ~26px 阶跃 ⇒ 是真跳变，须继续定位。")
    return 0


sys.exit(main())
