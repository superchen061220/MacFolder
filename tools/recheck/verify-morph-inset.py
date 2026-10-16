# D36：逐帧量"内部内容与外框四周的距离"是否等距（用户：「动画过程中没有保持内部与外框四周等距」）。
#
# 为什么必须逐帧量（此前判据的盲区）：
#   之前只比了**尺度**（frameScale vs contentScale）——那只能证明"缩放速率一致"，
#   **证明不了位置等距**。内容在框内的横向/纵向位置（尤其是形变期）与尺度是两件事。
#
# 判据（都在同一帧画面上量，自洽，不读布局数值）：
#   · 外框 = 不透明像素(alpha>20)的包围盒（形变期 = 窗口本身）
#   · 内容 = 高饱和像素(图标)的包围盒 + 白字像素(名称)的包围盒，两者取并集
#   · 左右距 = 内容左缘−外框左缘、外框右缘−内容右缘
#   · 上下距 = 内容上缘−外框上缘、外框下缘−内容下缘
#   等距 = 左右相等（在容差内），且上下相等。
#
# ⚠ 量测口径必须一次说清（否则又会像前几轮那样误报）：
#   · 图标边缘有抗锯齿 ⇒ 饱和阈值量到的块宽会**系统性偏小 2~3px**（实测 55 vs 60），
#     故左右距的**绝对差**有意义、绝对值偏大 2~3px；
#   · 名称文字比图标窄，故"内容并集"的左右缘由**图标**决定；上下缘由"图标顶"与"文字底"决定。
#
# 用法：& $py -X utf8 tools/recheck/verify-morph-inset.py <帧目录> [输出csv]
import os
import sys

from PIL import Image


def bbox(im, pred):
    px = im.convert("RGBA").load()
    w, h = im.size
    l, t, r, b = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            if pred(px[x, y]):
                if x < l:
                    l = x
                if x > r:
                    r = x
                if y < t:
                    t = y
                if y > b:
                    b = y
    if r < l or b < t:
        return None
    return (l, t, r, b)


def opaque(p):
    return p[3] > 20


def content(p):
    # 图标（高饱和）或名称（白字，高亮且不透明）
    r, g, b, a = p
    if a <= 40:
        return False
    if max(r, g, b) - min(r, g, b) > 60:      # 彩色图标
        return True
    return r > 200 and g > 200 and b > 200    # 白字


def main():
    d = sys.argv[1]
    csv = sys.argv[2] if len(sys.argv) > 2 else None
    files = sorted([f for f in os.listdir(d) if f.startswith("morph-p") and f.endswith(".png")],
                   key=lambda f: int("".join(c for c in f if c.isdigit())))
    if not files:
        print("没找到 morph-p*.png")
        return 2
    rows = []
    print("%-16s %-11s %-13s %-22s %s" % ("frame", "canvas", "outer_box", "content_box", "L/R/T/B 距  (左右差,上下差)"))
    bad = 0
    for f in files:
        im = Image.open(os.path.join(d, f))
        ob = bbox(im, opaque)
        cb = bbox(im, content)
        if ob is None or cb is None:
            print("%-16s %-11s  (量不到内容或外框，跳过)" % (f, "%dx%d" % im.size))
            continue
        L = cb[0] - ob[0]
        R = ob[2] - cb[2]
        T = cb[1] - ob[1]
        B = ob[3] - cb[3]
        dLR = L - R
        dTB = T - B
        flag = ""
        if abs(dLR) > 4:
            flag += " <左右不等"
        if abs(dTB) > 4:
            flag += " <上下不等"
        if flag:
            bad += 1
        print("%-16s %-11s %-13s %-22s L=%3d R=%3d T=%3d B=%3d  (%+d, %+d)%s"
              % (f, "%dx%d" % im.size, "%dx%d" % (ob[2] - ob[0] + 1, ob[3] - ob[1] + 1),
                 "%dx%d" % (cb[2] - cb[0] + 1, cb[3] - cb[1] + 1), L, R, T, B, dLR, dTB, flag))
        rows.append((f, L, R, T, B))
    print()
    print("不等距帧数 = %d / %d（容差 ±4px）" % (bad, len(rows)))
    if rows:
        # 趋势：把左右差按帧序列打印，看它是"恒定偏差"还是"中途漂移"
        print("左右差序列:", " ".join("%+d" % (r[1] - r[2]) for r in rows))
        print("上下差序列:", " ".join("%+d" % (r[3] - r[4]) for r in rows))
    if csv:
        with open(csv, "w", encoding="utf-8") as fh:
            fh.write("frame,L,R,T,B,dLR,dTB\n")
            for r in rows:
                fh.write("%s,%d,%d,%d,%d,%d,%d\n" % (r[0], r[1], r[2], r[3], r[4], r[1] - r[2], r[3] - r[4]))
        print("csv 已写出:", csv)
    return 0


sys.exit(main())
