# 针对性测量：空态几何 / 名称对比度 / 浅色主题 / 9+ 角标 / 5x4 留白
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from importlib import import_module
ap = import_module('audit-pixels')

D = 'docs/evidence/AUDIT-ui-20261207/render'


def panel_bbox(w, h, ch, buf, athr=8):
    minx, maxx, miny, maxy = w, -1, h, -1
    for y in range(h):
        for x in range(w):
            if ap.px(w, ch, buf, x, y)[3] >= athr:
                minx = min(minx, x); maxx = max(maxx, x)
                miny = min(miny, y); maxy = max(maxy, y)
    return minx, miny, maxx, maxy


print('=' * 70)
print('【1】空态几何（render/空态.png）')
w, h, ch, buf = ap.readpng(D + '/空态.png')
print('  画布 %dx%d' % (w, h))
bb = panel_bbox(w, h, ch, buf, 8)
print('  alpha>=8 的 bbox = %s  => 面板可见区 %dx%d' % (bb, bb[2]-bb[0]+1, bb[3]-bb[1]+1))
# 逐行找"非面板底色"的像素行（虚线/文字），按行统计亮像素数
print('  逐行亮像素（相对面板底色偏离 >40 的像素数），用于定位虚线与文字：')
rows = []
for y in range(h):
    n = 0
    xs = []
    for x in range(w):
        c = ap.px(w, ch, buf, x, y)
        if c[3] < 8:
            continue
        # 面板底色取该行中位亮度附近；这里用绝对阈值找"白"像素
        L = ap.lum(c)
        if L > 200:
            n += 1
            xs.append(x)
    rows.append((y, n, (min(xs), max(xs)) if xs else None))
for y, n, xr in rows:
    if n > 0:
        print('    y=%3d  whitePx=%4d  xRange=%s' % (y, n, xr))
print('  => 虚线常量 kEmptyDashWDip=192 / HDip=92（96dpi 下 192x92 px）')
print('     面板可见宽度仅 %d px ⇒ 虚线框左右边必然落在画布外' % (bb[2]-bb[0]+1))

print()
print('=' * 70)
print('【2】展开态名称文字对比度（render/3x3(9项).png，深色主题=白字）')
w, h, ch, buf = ap.readpng(D + '/3x3(9项).png')
bb = panel_bbox(w, h, ch, buf, 8)
print('  面板 bbox = %s (%dx%d)' % (bb, bb[2]-bb[0]+1, bb[3]-bb[1]+1))
# 名称带大约在每格底部 1/4；3x3 格 68 DIP，96dpi => 68px；pad 8
# 找最亮的文字像素与名称带背景众数
from collections import Counter
band_rows = range(int(h * 0.55), int(h * 0.98))
textpx = []
bgpx = Counter()
for y in band_rows:
    for x in range(bb[0], bb[2] + 1):
        c = ap.px(w, ch, buf, x, y)
        if c[3] < 8:
            continue
        L = ap.lum(c)
        if L > 235:
            textpx.append(c)
        elif 150 < L < 215:
            bgpx[(c[0] // 4 * 4, c[1] // 4 * 4, c[2] // 4 * 4)] += 1
if textpx:
    avg = tuple(sum(p[i] for p in textpx) // len(textpx) for i in range(3))
    print('  文字像素 %d 个，均值 RGB%s' % (len(textpx), avg))
if bgpx:
    mode = bgpx.most_common(1)[0][0]
    print('  名称带背景众数 RGB%s（%d px）' % (mode, bgpx.most_common(1)[0][1]))
    if textpx:
        print('  WCAG 对比度 = %.2f:1 （AA 正文需 4.5:1，大字 3:1）'
              % ap.contrast(avg, mode))

print()
print('=' * 70)
print('【3】浅色主题（render/B7b1-theme-light.png，深字）')
w, h, ch, buf = ap.readpng(D + '/B7b1-theme-light.png')
textpx = []
bgpx = Counter()
for y in range(int(h * 0.55), int(h * 0.98)):
    for x in range(0, w):
        c = ap.px(w, ch, buf, x, y)
        if c[3] < 8:
            continue
        L = ap.lum(c)
        if L < 90:
            textpx.append(c)
        elif 150 < L < 215:
            bgpx[(c[0] // 4 * 4, c[1] // 4 * 4, c[2] // 4 * 4)] += 1
if textpx:
    avg = tuple(sum(p[i] for p in textpx) // len(textpx) for i in range(3))
    print('  深色文字像素 %d 个，均值 RGB%s' % (len(textpx), avg))
if bgpx:
    mode = bgpx.most_common(1)[0][0]
    print('  名称带背景众数 RGB%s（%d px）' % (mode, bgpx.most_common(1)[0][1]))
    if textpx:
        print('  WCAG 对比度 = %.2f:1' % ap.contrast(avg, mode))

print()
print('=' * 70)
print('【4】5x4(20项) 面板与内容占用')
w, h, ch, buf = ap.readpng(D + '/5x4(20项).png')
bb = panel_bbox(w, h, ch, buf, 8)
print('  画布 %dx%d  面板 bbox=%s (%dx%d)' % (w, h, bb, bb[2]-bb[0]+1, bb[3]-bb[1]+1))

print()
print('=' * 70)
print('【5】收起态 9+ 角标（render/收起态(12项).png）')
w, h, ch, buf = ap.readpng(D + '/收起态(12项).png')
bb = panel_bbox(w, h, ch, buf, 8)
print('  画布 %dx%d  alpha>=8 bbox=%s' % (w, h, bb))
# 角标是白底圆 + 深字；找块右下区域的高亮圆
sub = []
for y in range(bb[1], bb[3] + 1):
    for x in range(bb[0], bb[2] + 1):
        c = ap.px(w, ch, buf, x, y)
        if c[3] >= 128 and ap.lum(c) > 230:
            sub.append((x, y))
if sub:
    xs = [p[0] for p in sub]; ys = [p[1] for p in sub]
    print('  高亮像素（角标底盘/白图标）范围 x=%d..%d y=%d..%d' % (min(xs), max(xs), min(ys), max(ys)))
print('  块边长 = %d px；微预览 3 列：块/4 图标 + 块/24 间距 + 块/12 内边距' % (bb[2]-bb[0]+1))
