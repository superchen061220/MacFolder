# D48 量测：**形变末帧的文字位置 vs 静止展开态的文字位置**。
#
# 用户上报：「展开到完全展开停止的一瞬间，内部的文字会出现一瞬间小范围的移动」
#   ⇒ 怀疑是"动画末帧"与"静止态"两条渲染路径给文字定的坐标不同（同 D43 那类端点硬切，
#     但这次差在**文字**而不是容器）。
#
# 代码上已看到两处差异（本脚本用来**证实**它们、并量出像素数）：
#   ① nameX：形变路径 = 图标中心 → `x + sz/2 − nameW/2`；
#            静止路径 = 格左 + 4 DIP → `cellX + 4*scale`
#   ② SetLineSpacing：静止路径调了，形变路径**没调** ⇒ 可能的纵向差
#
# 只量"格内名称带"（图标底边以下..格底），避免把图标像素混进来。
#
# 用法：& $py -X utf8 tools/recheck/verify-d48-name-jump.py <帧目录> <末帧名> <静止帧名>
import os
import sys

from PIL import Image


def text_boxes(path, cells, band_h):
    """返回每个格里"名称带"内近白像素的 bbox。"""
    im = Image.open(path).convert("RGBA")
    px = im.load()
    out = []
    for (cl, ct, cr, cb) in cells:
        y0 = ct + band_h
        y1 = cb
        l, t, r, b, n = 10 ** 9, 10 ** 9, -1, -1, 0
        for y in range(y0, min(y1, im.size[1])):
            for x in range(cl, min(cr, im.size[0])):
                R, G, B, A = px[x, y]
                if A > 128 and R >= 235 and G >= 235 and B >= 235:
                    n += 1
                    l = min(l, x); t = min(t, y); r = max(r, x); b = max(b, y)
        out.append((l, t, r, b, n))
    return out


def main():
    d = sys.argv[1]
    last = sys.argv[2]
    stat = sys.argv[3]
    # 展开态几何（本机 120dpi：面板 275、M=10、格 85、图标 60、图标在格内偏移 (10,1)）
    cells = []
    for row in range(3):
        for col in range(3):
            cl = 10 + col * 85
            ct = 10 + row * 85
            cells.append((cl, ct, cl + 85, ct + 85))
    band = 61   # 图标底边（1 + 60）以下算名称带
    a = text_boxes(os.path.join(d, last), cells, band)
    b = text_boxes(os.path.join(d, stat), cells, band)
    print("=== 名称带近白像素：末帧 %s  vs  静止 %s ===" % (last, stat))
    print("%-4s %-26s %-26s %s" % ("格", "末帧 bbox", "静止 bbox", "差(dx, dy)"))
    mdx = mdy = 0
    for i in range(9):
        x1, x2 = a[i], b[i]
        if x1[2] < 0 or x2[2] < 0:
            print("%-4d %-26s %-26s %s" % (i, "无", "无", "-"))
            continue
        dx = x1[0] - x2[0]
        dy = x1[1] - x2[1]
        if abs(dx) > abs(mdx): mdx = dx
        if abs(dy) > abs(mdy): mdy = dy
        print("%-4d (%3d,%3d)-(%3d,%3d) n=%-4d (%3d,%3d)-(%3d,%3d) n=%-4d dx=%+d dy=%+d"
              % (i, x1[0], x1[1], x1[2], x1[3], x1[4],
                 x2[0], x2[1], x2[2], x2[3], x2[4], dx, dy))
    print()
    print("最大水平差 = %+d px，最大垂直差 = %+d px" % (mdx, mdy))
    print("=> %s" % ("末帧与静止态文字位置**不一致**（就是用户看到的那一下移动）"
                     if (mdx or mdy) else "末帧与静止态文字位置一致"))
    return 0 if (mdx == 0 and mdy == 0) else 2


sys.exit(main())
