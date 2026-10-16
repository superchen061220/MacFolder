# -*- coding: utf-8 -*-
# MacFolder · D53 形状口径对照（独立复算，**不调用产品函数**）
#
# 为什么需要它（本项目纪律：曲线/形状是**观感取舍**，必须让用户看到再定）：
#   D53 修的是"运动在契约时长 72% 处硬停"这个缺陷 —— 根因是**标定口径**（包络 ≠ 值）加上
#   渲染侧 `p ≥ 1 → 终态` 的夹取。改口径会连带改变**形状**（中段快慢、有没有过冲），
#   而形状是用户看过才定的东西 ⇒ 本脚本把候选口径的曲线与关键指标一起算出来。
#
#   ⚠ 本文件是探针期望值的**来源**（`src/probe/ProbeWidget.cpp` 的"真实路径"那组断言）：
#     改口径必须同时改这里与探针，两处不一致时探针会红（这是刻意的）。
#
# 四列候选：
#   ① 现状(D53前)：包络口径 ω₀ = −ln(0.01)/(ζ·dur)，且被渲染侧 p≥1 夹住
#   ② A1 值口径(回落穿越落在 dur)：→ **本轮采纳**（过冲上屏、落点精确）
#   ③ B  首次穿越落在 dur：无过冲、全程最慢、落点精确（备选档：kShapeReturnAtDur=false）
#   ④ C  回弹型缓动曲线（bezier，非弹簧）：形状三样全中，但属**驱动决策变更**（D41/D42 选了弹簧）
#
# 关键指标（面板 275px、收起端 95px ⇒ 尺寸系数 275×(1−95/275) = 180px/单位进度）：
#   · 峰值 / 峰值时刻：过冲"看不看得见"、以及它是落在动画中段还是尾巴
#   · 末值残差：末帧吸附会跳多少像素
#   · "可见运动"末刻：每帧（8.33ms）尺寸变化首次 < 0.1px 的时刻 —— 硬停/提前静止的判据
#
# 用法：<bundled python> -X utf8 tools/recheck/mock-d53-shape.py [--png]
#   加 --png 会另写 docs/evidence/D53-shape-compare-<日期>.png（PIL 折线图，ASCII 标签）

import math
import sys
import datetime

K, C, M = 170.0, 20.86, 1.0
ZETA = C / (2.0 * math.sqrt(K * M))
DUR = 500.0
S0 = 95.0 / 275.0
PANEL = 275.0
PX_PER_UNIT = PANEL * (1.0 - S0)      # 进度 → 像素
FRAME_MS = 1000.0 / 120.0             # 本机 120Hz


def omega0_old(dur, z):
    """D45 包络口径（D53 前的产品口径）"""
    return 4.605170185988091 / (z * dur)


def omega0_val(dur, z):
    """D53 值口径：回落穿越（2π−φ）落在 dur"""
    s = math.sqrt(1.0 - z * z)
    return ((2.0 * math.pi - math.atan(s / z)) / dur) / s


def omega0_touch(dur, z):
    """D53 备选档：首次穿越（π−φ）落在 dur"""
    s = math.sqrt(1.0 - z * z)
    return ((math.pi - math.atan(s / z)) / dur) / s


def spring(t, z, w0):
    if t <= 0:
        return 0.0
    w1 = w0 * math.sqrt(1.0 - z * z)
    env = math.exp(-z * w0 * t)
    return 1.0 - env * ((z * w0) / w1 * math.sin(w1 * t) + math.cos(w1 * t))


def bez(t, p1, p2):
    c = 3.0 * p1
    b = 3.0 * (p2 - p1) - c
    a = 1.0 - c - b
    return ((a * t + b) * t + c) * t


def ease_bez(x, x1, y1, x2, y2):
    if x <= 0:
        return 0.0
    if x >= 1:
        return 1.0
    lo, hi = 0.0, 1.0
    for _ in range(80):
        mid = 0.5 * (lo + hi)
        if bez(mid, x1, x2) < x:
            lo = mid
        else:
            hi = mid
    return bez(0.5 * (lo + hi), y1, y2)


CANDS = [
    ('OLD envelope-calib (clamped at p>=1)',
     lambda x: min(spring(x * DUR, ZETA, omega0_old(DUR, ZETA)), 1.0)),
    ('A1 value-calib, return-crossing at dur  <== adopted by D53',
     lambda x: spring(x * DUR, ZETA, omega0_val(DUR, ZETA))),
    ('B  value-calib, first-crossing at dur (no overshoot)',
     lambda x: spring(x * DUR, ZETA, omega0_touch(DUR, ZETA))),
    ('C  back-out bezier(.4,1.18,.35,1) (not a spring)',
     lambda x: ease_bez(x, 0.4, 1.18, 0.35, 1.0)),
]


def metrics(f):
    peak, peak_at = 0.0, 0.0
    n = 8000
    for i in range(n + 1):
        x = i / n * 1.5
        v = f(x)
        if v > peak:
            peak, peak_at = v, x
    prev, vis_end = None, 1.0
    steps = int(1.5 * DUR / FRAME_MS) + 1
    for i in range(steps):
        x = min(i * FRAME_MS / DUR, 1.5)
        size = PANEL * (S0 + (1.0 - S0) * f(x))
        if prev is not None and x <= 1.0 and abs(size - prev) < 0.1:
            vis_end = min(vis_end, x)
        prev = size
    return peak, peak_at, f(1.0), vis_end


def main():
    print('zeta = %.12f   面板 %.0fpx   进度→像素 %.1f px/单位' % (ZETA, PANEL, PX_PER_UNIT))
    print('omega0 old=%.9f  val=%.9f  touch=%.9f'
          % (omega0_old(DUR, ZETA), omega0_val(DUR, ZETA), omega0_touch(DUR, ZETA)))
    hdr = ['x=t/dur'] + ['%8.4f' % x for x in (0.1, 0.2, 0.4, 0.6, 0.8, 1.0)]
    print('\n%-52s %s' % ('size (px) at', ' '.join(hdr[1:])))
    for nm, f in CANDS:
        row = ['%8.1f' % (PANEL * (S0 + (1.0 - S0) * f(x))) for x in (0.1, 0.2, 0.4, 0.6, 0.8, 1.0)]
        print('%-52s %s' % (nm[:52], ' '.join(row)))
    print('\n%-52s %s' % ('progress y at', ' '.join(hdr[1:])))
    for nm, f in CANDS:
        row = ['%8.4f' % f(x) for x in (0.1, 0.2, 0.4, 0.6, 0.8, 1.0)]
        print('%-52s %s' % (nm[:52], ' '.join(row)))
    print('\nkey metrics (contract %.0fms):' % DUR)
    for nm, f in CANDS:
        peak, peak_at, endv, vis_end = metrics(f)
        print('  %-52s peak=%.4f@%3.0f%%  |y(dur)-1|=%.2fpx  visible motion ends ~%3.0f%%'
              % (nm[:52], peak, 100 * peak_at, abs(endv - 1.0) * PX_PER_UNIT, 100 * vis_end))
    print('\n判读：')
    print('  · OLD：72% 处值已到 1（渲染侧夹住）⇒ 之后画面逐字节不变 ⇒ 这就是"硬停"。')
    print('  · A1（本轮）：过冲上屏（峰值 +1.52% = 2.7px），值在 dur 处精确落 1；')
    print('    代价：中段更快（y(0.4): 0.76 → 0.98），55% 后的回落只有 ~0.1px/帧（缓慢沉降）。')
    print('  · B（备选，一行可切）：无过冲，但"可见运动"一直持续到 100% ⇒ 最接近 D30 的"缓慢"。')
    print('  · C：形状三样全中，但要把驱动从弹簧换回缓动曲线（D41/D42 的决策变更，需用户拍板）。')

    if '--png' in sys.argv:
        try:
            from PIL import Image, ImageDraw
        except Exception as ex:                                    # pragma: no cover
            print('\n[skip png] PIL 不可用：%s' % ex)
            return
        W, H, PAD = 900, 560, 60
        img = Image.new('RGB', (W, H), (255, 255, 255))
        d = ImageDraw.Draw(img)
        ymin, ymax = 0.0, 1.08
        d.rectangle([PAD, PAD, W - PAD, H - PAD], outline=(0, 0, 0))
        d.text((PAD, 20), 'MacFolder D53 shape candidates: progress y(x), x = t/dur', fill=(0, 0, 0))
        cols = [(130, 130, 130), (200, 0, 0), (0, 110, 200), (0, 150, 60)]
        for frac in (0.0, 0.25, 0.5, 0.75, 1.0):
            yv = H - PAD - int((frac - ymin) / (ymax - ymin) * (H - 2 * PAD))
            d.line([PAD, yv, W - PAD, yv], fill=(225, 225, 225))
            d.text((8, yv - 6), '%.2f' % frac, fill=(0, 0, 0))
        for xi in range(0, 11):
            xv = PAD + int(xi / 10.0 * (W - 2 * PAD))
            d.line([xv, PAD, xv, H - PAD], fill=(245, 245, 245))
            d.text((xv - 6, H - PAD + 6), '%.1f' % (xi / 10.0), fill=(0, 0, 0))
        for k, (nm, f) in enumerate(CANDS):
            pts = []
            for i in range(0, 401):
                x = i / 400.0
                yv = min(max(f(x), ymin), ymax)
                pts.append((PAD + int(x * (W - 2 * PAD)),
                            H - PAD - int((yv - ymin) / (ymax - ymin) * (H - 2 * PAD))))
            d.line(pts, fill=cols[k % len(cols)], width=2)
            d.text((PAD + 8, PAD + 10 + 16 * k), '%s' % nm[:60], fill=cols[k % len(cols)])
        stamp = datetime.date.today().strftime('%Y%m%d')
        out = ('docs/evidence/D53-shape-compare-%s.png' % stamp)
        img.save(out)
        print('\n[ok] 对照图已写出：%s' % out)


if __name__ == '__main__':
    main()
