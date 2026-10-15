# D32/动画诊断：形变期「外框缩放」与「内部内容缩放」是否**同步**（用户上报"内部缩放和外框缩放不同步"）。
#
# 判据（都用真实渲染帧，不读布局数值）：
#   · 外框进度   P_frame = 当前外框边长 / 终态外框边长（外框 = 不透明像素的包围盒）
#   · 内容进度   P_icon  = 当前图标**间距** / 终态图标间距（用**饱和像素**分带取中心距；
#                          间距而不是尺寸，是因为它不受图标本身抗锯齿边缘影响，更稳）
#   同步 = 两者逐帧相等（容差 ±0.06）。若 P_frame 一路领先 P_icon，就是用户说的"内部跟不上"。
#
# 为什么用"间距比"而不是"图标宽度比"：图标有半透明边缘，阈值化会随尺寸系统性偏差；
#   而"两个图标中心的距离"是纯几何量，缩放时严格成比例。
#
# 用法：& $py -X utf8 tools/recheck/verify-morph-sync.py <形变帧目录> [输出png]
import os
import sys
from PIL import Image, ImageDraw


def frame_bbox(im):
    """外框：不透明像素（alpha>20）的包围盒。"""
    a = im.convert('RGBA').getchannel('A')
    bb = a.point(lambda v: 255 if v > 20 else 0).getbbox()
    return bb


def sat_bands(im, thresh=40, minrun=3):
    """彩色（饱和）像素在 x 方向的投影带 —— 用来定位各列图标。"""
    px = im.convert('RGB').load()
    w, h = im.size
    col = [0] * w
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            if max(r, g, b) - min(r, g, b) > thresh:
                col[x] += 1
    out, s = [], None
    for i, v in enumerate(col):
        if v >= minrun and s is None:
            s = i
        elif v < minrun and s is not None:
            out.append(((s + i - 1) / 2.0, i - s))
            s = None
    if s is not None:
        out.append(((s + w - 1) / 2.0, w - s))
    return out


def icon_pitch(im):
    """图标横向间距（第一、二个图标中心距）；量不到返回 -1。"""
    b = sat_bands(im)
    if len(b) < 2:
        return -1.0
    return b[1][0] - b[0][0]


def main():
    d = sys.argv[1]
    out_png = sys.argv[2] if len(sys.argv) > 2 else None
    files = sorted(
        [f for f in os.listdir(d) if f.startswith('morph-p') and f.endswith('.png')],
        key=lambda f: int(''.join(ch for ch in f if ch.isdigit())))
    if len(files) < 2:
        print('没找到形变帧（期望 morph-pNNN.png）')
        return 2
    rows = []
    for f in files:
        im = Image.open(os.path.join(d, f))
        bb = frame_bbox(im)
        pitch = icon_pitch(im)
        rows.append((f, im.size, bb, pitch))
    # 以**最后一帧**为终态基准
    last = rows[-1]
    fw_end = last[2][2] - last[2][0]
    fh_end = last[2][3] - last[2][1]
    p_end = last[3]
    print('终态基准: 外框 %dx%d  图标间距 %.1fpx  (%s)' % (fw_end, fh_end, p_end, last[0]))
    print('%-18s %-12s %-14s %-8s %-8s %-8s' % ('frame', 'canvas', 'frame_wh', 'P_frame', 'P_icon', 'diff'))
    bad = 0
    vis = []
    for (f, size, bb, pitch) in rows:
        fw = bb[2] - bb[0]
        fh = bb[3] - bb[1]
        pf = fw / float(fw_end) if fw_end else 0.0
        pi = (pitch / p_end) if (pitch > 0 and p_end > 0) else -1.0
        diff = (pi - pf) if pi >= 0 else float('nan')
        flag = ''
        if pi >= 0 and abs(diff) > 0.06:
            flag = '  <== 不同步'
            bad += 1
        print('%-18s %-12s %-14s %-8.3f %-8.3f %-8.3f%s'
              % (f, '%dx%d' % size, '%dx%d' % (fw, fh), pf, pi, diff, flag))
        vis.append((f, size, bb, pf, pi))
    print()
    print('不同步帧数 = %d / %d（容差 ±0.06）' % (bad, len(rows)))
    print('结论: %s' % ('PASS（内外部同步）' if bad == 0 else 'FAIL（存在不同步）'))

    if out_png:
        # 画两条曲线（同一坐标系）
        W, H, pad = 760, 420, 60
        canvas = Image.new('RGB', (W, H), (24, 26, 32))
        dr = ImageDraw.Draw(canvas)
        dr.line([(pad, H - pad), (W - 20, H - pad)], fill=(90, 96, 112))
        dr.line([(pad, H - pad), (pad, 20)], fill=(90, 96, 112))
        dr.text((pad, 8), 'D32 morph sync: P_frame (green) vs P_icon (cyan), -1..1 tolerance band', fill=(230, 232, 240))
        n = len(vis)
        def X(i): return pad + (W - 20 - pad) * (i / float(max(1, n - 1)))
        def Y(v): return (H - pad) - (H - pad - 20) * max(0.0, min(1.0, v))
        for i, (f, size, bb, pf, pi) in enumerate(vis):
            if i:
                f0, s0, b0, pf0, pi0 = vis[i - 1]
                dr.line([(X(i - 1), Y(pf0)), (X(i), Y(pf))], fill=(140, 220, 160), width=2)
                if pi >= 0 and pi0 >= 0:
                    dr.line([(X(i - 1), Y(pi0)), (X(i), Y(pi))], fill=(120, 220, 255), width=2)
        for i, (f, size, bb, pf, pi) in enumerate(vis):
            dr.ellipse([X(i) - 3, Y(pf) - 3, X(i) + 3, Y(pf) + 3], fill=(140, 220, 160))
            if pi >= 0:
                dr.ellipse([X(i) - 3, Y(pi) - 3, X(i) + 3, Y(pi) + 3], fill=(120, 220, 255))
        canvas.save(out_png)
        print('曲线图已写出: %s' % out_png)
    return 0 if bad == 0 else 2


sys.exit(main())
