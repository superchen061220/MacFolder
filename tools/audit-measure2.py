# 精确测量：按 D33 格几何（pad 8 + n*68）定位名称带，测文字/背景对比度
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from importlib import import_module
from collections import Counter
ap = import_module('audit-pixels')

D = 'docs/evidence/AUDIT-ui-20261207/render'
PAD, CELL = 8, 68


def analyze(path, label, text_is_dark):
    w, h, ch, buf = ap.readpng(path)
    cols = round((w - 2 * PAD) / CELL)
    rows = round((h - 2 * PAD) / CELL)
    print('=' * 72)
    print('%s  画布 %dx%d  => %d 列 x %d 行（pad=%d cell=%d）' % (label, w, h, cols, rows, PAD, CELL))
    # 名称带：每格最底部 22px（格高 68 - 图标 48 - 间隙）
    band_h = 22
    texts, bgs = [], Counter()
    for r in range(rows):
        for c in range(cols):
            x0 = PAD + c * CELL
            y0 = PAD + r * CELL + CELL - band_h
            for y in range(y0, y0 + band_h):
                for x in range(x0, x0 + CELL):
                    if x >= w or y >= h:
                        continue
                    p = ap.px(w, ch, buf, x, y)
                    if p[3] < 8:
                        continue
                    L = ap.lum(p)
                    if text_is_dark:
                        is_text = L < 70
                    else:
                        is_text = L > 225
                    if is_text:
                        texts.append(p)
                    else:
                        bgs[(p[0] // 2 * 2, p[1] // 2 * 2, p[2] // 2 * 2)] += 1
    if not texts:
        print('  未找到文字像素')
        return
    avg = tuple(sum(p[i] for p in texts) // len(texts) for i in range(3))
    # 背景取"文字带内非文字像素"的众数（玻璃底色）
    mode, cnt = bgs.most_common(1)[0]
    # 背景也取中位亮度附近的均值，更稳
    mid = [k for k, v in bgs.items() if 0.8 * ap.lum(mode) < ap.lum(k) < 1.25 * ap.lum(mode)]
    bavg = tuple(sum(k[i] for k in mid) // max(1, len(mid)) for i in range(3)) if mid else mode
    print('  文字像素 %d，均值 RGB%s' % (len(texts), avg))
    print('  名称带背景众数 RGB%s（%d px）；邻近均值 RGB%s' % (mode, cnt, bavg))
    print('  WCAG 对比度（文字 vs 背景众数）= %.2f:1' % ap.contrast(avg, mode))
    print('  WCAG 对比度（文字 vs 背景均值）= %.2f:1' % ap.contrast(avg, bavg))
    print('  判据：AA 正文 4.5:1 / 大字 3:1；实测 %s'
          % ('达标' if ap.contrast(avg, bavg) >= 4.5 else
             ('仅达大字' if ap.contrast(avg, bavg) >= 3.0 else '不达标')))
    # 背景亮度分布
    Ls = sorted(ap.lum(k) for k in bgs)
    if Ls:
        print('  背景亮度范围 %.0f..%.0f（中位 %.0f）' % (Ls[0], Ls[-1], Ls[len(Ls) // 2]))


analyze(D + '/3x3(9项).png', '【A】3x3 深色主题（白字）', text_is_dark=False)
analyze(D + '/B7b1-theme-light.png', '【B】3x3 浅色主题（深字）', text_is_dark=True)

# ---- 空态：灵敏检测虚线 ----
print()
print('=' * 72)
print('【C】空态虚线框与文字定位（灵敏检测：与面板底色偏离 >18）')
w, h, ch, buf = ap.readpng(D + '/空态.png')
print('  画布 %dx%d；面板可见区 y=6..89（152x84）' % (w, h))
for y in range(h):
    xs = []
    for x in range(w):
        p = ap.px(w, ch, buf, x, y)
        if p[3] < 8:
            continue
        # 面板底色：取该行 x=75 附近（中部）
        base = ap.px(w, ch, buf, min(w - 1, 75), y)
        if abs(ap.lum(p) - ap.lum(base)) > 18:
            xs.append(x)
    if xs:
        # 分段显示连续区间
        segs = []
        s = xs[0]; prev = xs[0]
        for x in xs[1:]:
            if x != prev + 1:
                segs.append((s, prev)); s = x
            prev = x
        segs.append((s, prev))
        if len(segs) <= 12:
            print('    y=%3d  %s' % (y, ' '.join('%d-%d' % sg for sg in segs)))
        else:
            print('    y=%3d  %d 段，x=%d..%d' % (y, len(segs), xs[0], xs[-1]))
print('  虚线常量：kEmptyDashWDip=192 HDip=92 radius=18（96dpi）')
print('  绘制原点 dx = panel.left + (panelW-192)/2 = 0 + (152-192)/2 = -20  => 左边缘 x=-20（画布外）')
print('  dy = panel.top + 16 = 6+16 = 22；虚线框 y=22..114 ⇒ 底边 114 > 画布 96（画布外）')
print('  文字行1 y=dy+8..dy+44 = 30..66；文字行2 y=dy+44..dy+80 = 66..102 ⇒ 行2 底 102 > 面板下缘 89')
