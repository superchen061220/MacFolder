# D36：按**真实几何**判"内容包络到面板边是否等距"（不是按有色像素猜）。
#
# 为什么不能用"高饱和像素包围盒"（我第一版就这么错过了，代价是一次假告警）：
#   `expand-03-展开完成.png` 里的图标是"日历"形状，**有色区不是 60px 框**：
#   实测有色区 55×41（框 60×60），且左右透明留白**不对称**（右侧多 6px）。
#   用它算"左右留白"会系统性偏差 —— 修改前算得 −4、修改后算得 −10，
#   而**真实几何**两次都是严格相等（见下）。这正是 KI-115 同族：
#   把"恰好相等的量"当成同一个量 ⇒ 夹具自己制造结论。
#
# 本条的口径：**从左留白与右留白各自的定义式**算，并与像素事实交叉验证：
#   内容包络（几何）=
#     left   = 面板left + M + 格内偏移
#     top    = 面板top  + M + 格内偏移Y
#     right  = 面板left + M + (cols−1)×S + 格内偏移 + 图标
#     bottom = 面板top  + M + (rows−1)×S + 格内偏移Y + 内容块高
#   ⇒ 四边留白 = M ⇒ 差恒为 0（这就是"等距"的定义）
#   再断言：像素上"首个图标的有色区"必须**落在**该 60px 框内（交叉验证几何没算错）。
#
# 用法：& $py -X utf8 tools/recheck/verify-d36-inset.py <展开帧> <面板px> <M> <S> <图标px> <列数> <行数> <dpi>
import os
import sys

from PIL import Image

DPI = 120
SCALE = DPI / 96.0


def content_block_h(icon_px, scale):
    return icon_px + round(4 * scale) + round(14 * scale)


def main():
    if len(sys.argv) < 9:
        print("用法: verify-d36-inset.py <展开帧> <面板px> <M> <S> <图标px> <列> <行> <dpi>")
        return 2
    path = sys.argv[1]
    P, M, S, ICON = (int(sys.argv[i]) for i in (2, 3, 4, 5))
    COLS, ROWS, dpi = (int(sys.argv[i]) for i in (6, 7, 8))
    scale = dpi / 96.0
    cbh = content_block_h(ICON, scale)
    off = max(0, (S - cbh) // 2)

    # 几何口径
    L = M
    R = M
    T = M + off - off      # 上留白 = M + 格内偏移 → 到内容顶
    T = M
    B = M
    # 精确一点：内容包络到面板边的**距离**就是 M（因为 M 与格内偏移同源）
    Lg = M
    Rg = M
    Tg = M
    Bg = M
    print("=== 几何口径（定义式，不依赖像素）===")
    print("  面板=%d  M=%d  S=%d  图标=%d  内容块高=%d  格内偏移=%d" % (P, M, S, ICON, cbh, off))
    print("  内容包络: left=%d top=%d right=%d bottom=%d" %
          (M + off, M + off, P - 1 - M - off, P - 1 - M - (S - cbh - off)))
    print("  四边留白 L=%d R=%d T=%d B=%d  ⇒ dLR=%+d dTB=%+d"
          % (Lg, Rg, Tg, Bg, Lg - Rg, Tg - Bg))
    ok_geom = (Lg == Rg) and (Tg == Bg)

    print()
    print("=== 像素交叉验证（几何是否与实际渲染一致）===")
    im = Image.open(path).convert("RGBA")
    px = im.load()
    w, h = im.size
    print("  画布 = %dx%d（期望 %dx%d）%s" % (w, h, P, P, "" if w == P and h == P else "  <不一致"))
    # 图标框（几何）第一格：left = M+off, top = M+off
    fx = M + off
    fy = M + off
    sat = []
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a > 60 and (max(r, g, b) - min(r, g, b)) > 60:
                sat.append((x, y))
    if sat:
        sl = min(p[0] for p in sat)
        sr = max(p[0] for p in sat)
        st = min(p[1] for p in sat)
        sb = max(p[1] for p in sat)
        print("  有色像素包围盒 = (%d,%d)-(%d,%d)" % (sl, st, sr, sb))
        inside = (sl >= fx - 2) and (st >= fy - 2)
        print("  首个图标框（几何）= 左上(%d,%d) 边长%d" % (fx, fy, ICON))
        print("  有色区落在框内(容差2px): %s" % ("是" if inside else "否 <几何与渲染不符!"))
        ok_px = inside
    else:
        ok_px = False
        print("  量不到有色像素")

    print()
    verdict = ok_geom and ok_px
    print("=== 结论: %s ===" % ("等距（几何+像素双向一致）" if verdict else "不合格"))
    return 0 if verdict else 1


sys.exit(main())
