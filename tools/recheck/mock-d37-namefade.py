# D37 改码前确认件：名称淡入区间对照（用户：「因为内部下方显示文字，让收缩时会产生下方间距大的问题」）。
#
# 背景（实测，见 docs/evidence/D37-*）：
#   展开动画逐帧量四边距 ⇒ **中间三帧下方留白比上方大 23~25px**：
#     p=25: T=23 B=46 | p=50: T=27 B=51 | p=75: T=25 B=50 | 终态 p=100: T=23 B=18
#   原因（代码事实）：名称淡入 = `clamp((t − 0.70)/0.22, 0, 1)` ⇒ **t<0.70 时名称完全不画**；
#   而外框按**最终布局**（含名称行）长大 ⇒ "框已按有文字的样子长好、文字却还没出现"，
#   那段空白落在下方 ⇒ 视觉上"下距过大"。
#
# 本件做什么：不改产品代码，先用**真实帧**把"名称在此刻是否可见"叠加标出来，
#   让"哪一段区间开始出现文字"这件事可被肉眼判定，再决定改哪个数。
#   做法 = 取若干进度 t 的真实渲染帧，在每帧上叠一条"名称带应处位置"的标尺
#   （位置由几何算出：格内偏移 + 图标高 + 间隙），并标出该 t 下的 nameAlpha。
#
# 用法：& $py -X utf8 tools/recheck/mock-d37-namefade.py <改码前帧目录> <输出png>
import os
import sys

from PIL import Image, ImageDraw

# 与产品同值（120dpi）
DPI = 120
SCALE = DPI / 96.0
S = 85
ICON = 60
M = 10
NAME_GAP = round(4 * SCALE)      # 5
NAME_LINE = round(14 * SCALE)    # 18
CBH = ICON + NAME_GAP + NAME_LINE  # 83
OFF = (S - CBH) // 2               # 1

# 候选淡入区间（起点, 终点）
VARIANTS = [
    ("现状 0.70->0.92", 0.70, 0.92),
    ("A1   0.45->0.70", 0.45, 0.70),
    ("A2   0.35->0.60", 0.35, 0.60),
]

PROBES = [0.25, 0.35, 0.50, 0.65, 0.75]


def alpha_at(t, a, b):
    if b <= a:
        return 0.0
    v = (t - a) / (b - a)
    return max(0.0, min(1.0, v))


def main():
    if len(sys.argv) < 3:
        print("用法: mock-d37-namefade.py <帧目录> <输出png>")
        return 2
    d = sys.argv[1]
    out = sys.argv[2]

    # 组图：行 = 候选区间，列 = 进度；格内画真实帧 + 标注
    cellw = 200
    cellh = 220
    headh = 30
    W = cellw * len(PROBES) + 20
    H = cellh * len(VARIANTS) + headh + 20
    canvas = Image.new("RGBA", (W, H), (28, 30, 36, 255))
    dr = ImageDraw.Draw(canvas)

    for ci, t in enumerate(PROBES):
        dr.text((10 + ci * cellw, 8), "t=%.2f" % t, fill=(255, 255, 255, 255))

    for ri, (label, a, b) in enumerate(VARIANTS):
        y0 = headh + ri * cellh
        dr.text((6, y0 + 4), label, fill=(180, 220, 255, 255))
        for ci, t in enumerate(PROBES):
            x0 = 10 + ci * cellw
            # 找一张最接近 t 的真实帧
            name = None
            for cand in ("morph-p%03d.png" % int(t * 100 + 0.5),
                         "anim-lp-%03d.png" % int(t * 100 + 0.5)):
                p = os.path.join(d, cand)
                if os.path.exists(p):
                    name = p
                    break
            if name is None:
                dr.text((x0 + 8, y0 + 40), "(无 %d%% 帧)" % int(t * 100), fill=(255, 120, 120, 255))
                continue
            im = Image.open(name).convert("RGBA")
            # 缩放到格内
            maxw, maxh = cellw - 30, cellh - 70
            sc = min(maxw / im.width, maxh / im.height, 1.6)
            im2 = im.resize((max(1, int(im.width * sc)), max(1, int(im.height * sc))), Image.LANCZOS)
            canvas.alpha_composite(im2, (x0 + 15, y0 + 26))
            # 标注 nameAlpha（该候选区间下）
            al = alpha_at(t, a, b)
            vis = "文字不可见" if al < 0.01 else ("文字 alpha=%.2f" % al)
            col = (255, 130, 130, 255) if al < 0.01 else (140, 255, 170, 255)
            dr.text((x0 + 15, y0 + 30 + im2.height + 2), vis, fill=col)
            # 名称带应处位置（几何）：从帧顶部起算
            #   帧 = 面板（形变期窗口逐轴铺满面板）⇒ 名称带 y = (M + OFF + ICON + NAME_GAP) * sc
            ny = int((M + OFF + ICON + NAME_GAP) * sc)
            if ny < im2.height:
                dr.line([(x0 + 15, y0 + 26 + ny), (x0 + 15 + im2.width, y0 + 26 + ny)],
                        fill=(255, 214, 120, 200), width=1)

    canvas.save(out)
    print("已写出:", out)
    print()
    print("参数：S=%d ICON=%d CBH=%d OFF=%d" % (S, ICON, CBH, OFF))
    print("候选区间与各进度下的 nameAlpha：")
    for label, a, b in VARIANTS:
        vals = " ".join("%.2f" % alpha_at(t, a, b) for t in PROBES)
        print("  %-16s %s" % (label, vals))
    print("  进度:            " + " ".join("%.2f" % t for t in PROBES))
    return 0


sys.exit(main())
