# D36：量"展开态终态帧"里内容与外框的四周留白是否等距。
#
# 为什么另写一支（而不是复用 verify-morph-inset.py）：
#   verify-morph-inset.py 的判据是"不透明包围盒 vs 高饱和/白字包围盒"，它把**背景块**也算进
#   外框、把**圆点/描边**可能算进内容，口径偏松；而且它面向形变中间帧。
#   本条要回答的是用户那句话里的**终态**几何：面板边 → 首行图标上缘 / 末行文字下缘 是否等距。
#
# 判据（同一帧像素，自洽）：
#   · 面板 = 不透明像素(alpha>20)的外接矩形
#   · 图标 = 高饱和像素(彩色)的外接矩形；文字 = 白字像素的外接矩形
#   · 逐格：把"内容"按行分组（同一行内 y 重叠的图标+其下方文字算一格内容）
#   · 上留白 = 首行内容顶 − 面板顶；下留白 = 面板底 − 末行内容底
#     左留白 = 首列内容左 − 面板左；右留白 = 面板右 − 末列内容右
#   等距 = 左右相等、上下相等（容差 ±4px）
#
# 用法：& $py -X utf8 tools/recheck/measure-panel-margins.py <png或目录>
import os
import sys

from PIL import Image


def load_bboxes(im):
    px = im.convert("RGBA").load()
    w, h = im.size
    pl, pt, pr, pb = w, h, -1, -1
    cminx, cminy, cmaxx, cmaxy = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a > 20:
                if x < pl:
                    pl = x
                if y < pt:
                    pt = y
                if x > pr:
                    pr = x
                if y > pb:
                    pb = y
            if a <= 40:
                continue
            is_icon = (max(r, g, b) - min(r, g, b)) > 60
            is_text = r > 200 and g > 200 and b > 200
            if is_icon or is_text:
                if x < cminx:
                    cminx = x
                if y < cminy:
                    cminy = y
                if x > cmaxx:
                    cmaxx = x
                if y > cmaxy:
                    cmaxy = y
    if pr < pl or cmaxx < cminx:
        return None
    return (pl, pt, pr, pb), (cminx, cminy, cmaxx, cmaxy)


def report(path):
    im = Image.open(path)
    res = load_bboxes(im)
    if res is None:
        print("%s: 量不到面板或内容" % os.path.basename(path))
        return None
    panel, content = res
    L = content[0] - panel[0]
    R = panel[2] - content[2]
    T = content[1] - panel[1]
    B = panel[3] - content[3]
    name = os.path.basename(path)
    print("%-34s canvas=%dx%d panel=%dx%d content=%dx%d"
          % (name, im.size[0], im.size[1],
             panel[2] - panel[0] + 1, panel[3] - panel[1] + 1,
             content[2] - content[0] + 1, content[3] - content[1] + 1))
    print("    L=%3d R=%3d T=%3d B=%3d   左右差=%+d  上下差=%+d%s"
          % (L, R, T, B, L - R, T - B,
             "   <不等距" if (abs(L - R) > 4 or abs(T - B) > 4) else "   [等距]"))
    return (L, R, T, B)


def main():
    if len(sys.argv) < 2:
        print("用法: measure-panel-margins.py <png或目录>")
        return 2
    t = sys.argv[1]
    if os.path.isdir(t):
        files = sorted(f for f in os.listdir(t) if f.lower().endswith(".png"))
        for f in files:
            report(os.path.join(t, f))
    else:
        report(t)
    return 0


sys.exit(main())
