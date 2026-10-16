# D38 改码前确认件：收起动画"末端补形变"的临界点对照。
#
# 用户上报（原话）：「过度动画不完整，收缩时会到一个大小后立刻变成一格大小，中间无过程」。
#
# 复现（探针既有轨迹，--test-widget）：
#   收起轨迹：展开=275x275 → 末帧=86x86，随后窗口直接变 120x85（收起态）。
#   #44(111x111) #48(99x99) #52(91x91) #56(86x86) …
#
# 根因（实测，见下方几何）：
#   GrowRect 为修"内外缩放不同步"（D34）改用**单一等比因子** s：
#     s0 = min(w0/w1, h0/h1) = min(120/275, 85/275) = 0.3091
#     w = w1·s, h = h1·s   ⇒ w 恒等于 h（w1 == h1 == 275）⇒ 输出**永远是正方形**
#   而**收起态 120x85 不是正方形** ⇒ 等比插值**在数学上到不了这个端点**：
#     p=0 给 85x85（不是 120x85）⇒ 端点不保真 ⇒ 末段"停住 + 硬跳 34px"。
#
# 本件做什么：把三种候选的**尺寸-进度曲线**画出来（不依赖产品代码），
#   让"末段是否连续、在哪一点开始补形变"一眼可判，再决定改哪个数。
#
# 用法：& $py -X utf8 tools/recheck/mock-d38-collapse-tail.py <输出png>
import sys

from PIL import Image, ImageDraw

# 产品真实两端（px，120dpi）
W0, H0 = 120, 85      # 收起态包围盒（块 60 + 标签带）
W1, H1 = 275, 275     # 展开态面板

# 注意：GrowRect 的 p 是"插值参数"，展开时 p=progress，收起时 p=1−progress。
# 这里统一画"p 从 0(收起) 到 1(展开)"的尺寸曲线。
VARIANTS = [
    ("A(p>0.85 起补)", 0.85),
    ("A(p>0.75 起补)", 0.75),
    ("A(p>0.92 起补)", 0.92),
]


def grow_equal_ratio(p):
    """现行（D34）：单一等比因子 ⇒ 输出恒为正方形。"""
    s0 = min(W0 / W1, H0 / H1)
    s = s0 + (1.0 - s0) * p
    return W1 * s, H1 * s


def grow_with_tail(p, k):
    """方案 A：p ≤ k 走等比；p > k 在等比结果上把宽/高分别补到端点。"""
    w, h = grow_equal_ratio(p)
    if p <= k:
        return w, h
    # 用 (p−k)/(1−k) 作为补形变进度，从"等比末值"插到"真实端点"
    u = (p - k) / (1.0 - k)
    we, he = grow_equal_ratio(k)               # 交接点的等比值
    return we + (W0 - we) * u if False else (w + (W0 * (1 - 0) - w) * 0), h  # 占位，见下


def tail_correct(p, k):
    """方案 A（正式版）：
       p ≥ k：等比（单一 s）——保住 D34 的"不形变"
       p < k：把 **等比曲线在 k 处的值** 作为新起点，逐轴线性插到真实端点 (W0,H0)。

       ⚠ 方向：本函数以 p=0 为**收起端**、p=1 为展开端。
         等比曲线在 p=0 只到 85x85（到不了 120x85），所以"补形变"必须发生在
         **p 靠近 0 的那一段**（收起动画的**末尾**），即 p < k。
    """
    if p >= k:
        return grow_equal_ratio(p)
    wk, hk = grow_equal_ratio(k)
    u = (k - p) / k                     # p=k → u=0（交接点）；p=0 → u=1（真实端点）
    return wk + (W0 - wk) * u, hk + (H0 - hk) * u


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "docs/evidence/D38-collapse-tail-models-20261016.png"
    N = 200
    cw, ch = 520, 300
    W = cw * 1 + 40
    H = ch * len(VARIANTS) + 60
    im = Image.new("RGB", (W, H), (26, 28, 34))
    d = ImageDraw.Draw(im)

    def plot(y0, title, fn, color):
        d.text((16, y0 + 4), title, fill=(200, 220, 255))
        x0, y1 = 60, y0 + ch - 40
        x1 = cw - 20
        # 轴
        d.line([(x0, y1), (x1, y1)], fill=(90, 95, 110))
        d.line([(x0, y0 + 20), (x0, y1)], fill=(90, 95, 110))
        d.text((x0 - 45, y1 - 6), "p=0", fill=(150, 155, 170))
        d.text((x1 - 26, y1 + 4), "p=1", fill=(150, 155, 170))
        maxv = 290.0
        wpts, hpts = [], []
        for i in range(N + 1):
            p = i / N
            w, h = fn(p)
            px = x0 + (x1 - x0) * p
            wpts.append((px, y1 - (y1 - (y0 + 20)) * (w / maxv)))
            hpts.append((px, y1 - (y1 - (y0 + 20)) * (h / maxv)))
        d.line(wpts, fill=(120, 200, 255), width=2)
        d.line(hpts, fill=(255, 190, 120), width=2)
        d.text((cw - 150, y0 + 22), "蓝=宽 橙=高", fill=(170, 175, 190))
        # 末值标注
        we, he = fn(0.0)
        d.text((x0 + 6, y1 - (y1 - (y0 + 20)) * (we / maxv) - 14),
               "p=0: %.0fx%.0f" % (we, he), fill=color)

    plot(10, "现行（D34 纯等比）：p=0 给 85x85，端点 120x85 **到不了** ⇒ 末段停住+硬跳",
         grow_equal_ratio, (255, 130, 130))
    for i, (name, k) in enumerate(VARIANTS):
        plot(10 + (i + 1) * ch, "%s：k 处交接，之后逐轴补到 120x85" % name,
             lambda p, kk=k: tail_correct(p, kk), (140, 255, 170))

    im.save(out)
    print("已写出:", out)
    print()
    print("两端：收起 %dx%d   展开 %dx%d" % (W0, H0, W1, H1))
    print()
    print("%-18s %-14s %-14s %-14s" % ("variant", "p=0", "p=0.5", "p=0.85"))
    for name, k in VARIANTS:
        a = tail_correct(0.0, k)
        b = tail_correct(0.5, k)
        c = tail_correct(0.85, k)
        print("%-18s %-14s %-14s %-14s" % (name,
              "%.1fx%.1f" % a, "%.1fx%.1f" % b, "%.1fx%.1f" % c))
    print("%-18s %-14s %-14s %-14s" % ("(现行纯等比)",
          "%.1fx%.1f" % grow_equal_ratio(0.0),
          "%.1fx%.1f" % grow_equal_ratio(0.5),
          "%.1fx%.1f" % grow_equal_ratio(0.85)))
    return 0


sys.exit(main())
