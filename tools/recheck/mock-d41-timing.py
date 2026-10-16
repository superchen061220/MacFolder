# D41 改码前确认件：把动画里**所有独立的时序曲线**画在同一张图上，
#   让"哪两个属性不同步"肉眼可见（用户诉求：完全复刻苹果那样的丝滑效果）。
#
# 为什么要这张图（本轮的核心判断）：
#   苹果的"丝滑"不是因为它是弹簧，而是因为**所有视觉属性由同一个进度驱动**。
#   我们的现状是**多条曲线各自为政**：
#     · 外框尺寸        ← progress（已缓动）
#     · 内容插值/单一趟  ← pc = morphReversed ? 1-progress : progress
#     · 名称淡入         ← clamp((pc - 0.40) / 0.26)      ← 另一次线性重映射
#     · 块/面板交叉淡变  ← BlockAlphaFor(pc) / PanelAlphaFor(pc)（0.15..0.30 的窗口）
#     · 生长帧数锁定     ← D35 的 frameIndex/60，再过一次 Ease
#   实测后果（修正夹具后逐帧量收起）：名称消失的那一帧，下留白从 24 跳到 50（+26px）。
#
# 本件输出两张图：
#   图 A「现状」：把上述各属性随**时间进度**的取值画在同一坐标里，标出错配区。
#   图 B「目标」：同一条进度驱动全部属性（含弹簧候选曲线），说明"同步"长什么样。
#
# 用法：& $py -X utf8 tools/recheck/mock-d41-timing.py <输出png>
import sys

from PIL import Image, ImageDraw

W, H = 980, 620


def cubic_bezier(x, x1, y1, x2, y2):
    """CSS cubic-bezier：给时间进度 x，反解参数 t 再求 y（与产品 Animator::EaseWith 同法）。"""
    def bx(t):
        return 3 * (1 - t) ** 2 * t * x1 + 3 * (1 - t) * t ** 2 * x2 + t ** 3

    def by(t):
        return 3 * (1 - t) ** 2 * t * y1 + 3 * (1 - t) * t ** 2 * y2 + t ** 3

    lo, hi = 0.0, 1.0
    for _ in range(60):
        mid = (lo + hi) / 2
        if bx(mid) < x:
            lo = mid
        else:
            hi = mid
    return by((lo + hi) / 2)


def ease_expand(x):
    return cubic_bezier(x, 0.4, 0.0, 0.2, 1.0)


def clamp01(v):
    return 0.0 if v < 0 else (1.0 if v > 1 else v)


def name_alpha_current(pc):
    """现行：t 0.40→0.66 线性淡入。"""
    return clamp01((pc - 0.40) / 0.26)


def block_alpha(pc):
    if pc <= 0.15:
        return 1.0
    if pc >= 0.30:
        return 0.0
    return (0.30 - pc) / 0.15


def panel_alpha(pc):
    if pc <= 0.15:
        return 0.0
    if pc >= 0.30:
        return 1.0
    return (pc - 0.15) / 0.15


def spring(t, zeta=0.78, omega0=0.030):
    """欠阻尼弹簧阶跃响应（与 wobble 的 underdamped 分支同式，略去初速项）。

    ⚠ 单位约定（第一版写错过，如实留痕）：`wobble` 里 `omega0 = sqrt(k/m)/1000`
      的单位是 **rad/ms**，故 `t` 必须是**毫秒**。本函数的 `t` 参数同样是毫秒。
      曲线按"归一化时间"画（横轴 0..1 表示整段动画），因此下面用 `t * DURATION_MS` 换算。

    y(t) = 1 - e^(-ζω₀t) * (cos(ω₁t) + ζω₀/ω₁ * sin(ω₁t))
    """
    import math
    t = t * DURATION_MS
    if zeta < 1.0:
        w1 = omega0 * math.sqrt(1.0 - zeta * zeta)
        env = math.exp(-zeta * omega0 * t)
        return 1.0 - env * (math.cos(w1 * t) + (zeta * omega0 / w1) * math.sin(w1 * t))
    if zeta == 1.0:
        env = math.exp(-omega0 * t)
        return 1.0 - env * (1.0 + omega0 * t)
    return 1.0


# 归一化横轴的"整段时长"（ms）。取 500ms（现行展开契约）作为画图基准。
DURATION_MS = 500.0


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "docs/evidence/D41-timing-curves-20261016.png"
    im = Image.new("RGB", (W, H), (26, 28, 34))
    d = ImageDraw.Draw(im)

    # ---------- 图 A：现状（多条曲线） ----------
    x0, y0, x1, y1 = 70, 50, W - 40, 280
    d.text((20, 18), "A. 现状：多条独立曲线（时间进度 = 横轴）", fill=(210, 225, 255))
    d.line([(x0, y1), (x1, y1)], fill=(90, 95, 110))
    d.line([(x0, y0), (x0, y1)], fill=(90, 95, 110))
    d.text((x0 - 55, y0 - 6), "1.0", fill=(150, 155, 170))
    d.text((x0 - 55, y1 - 8), "0.0", fill=(150, 155, 170))
    d.text((x1 - 60, y1 + 5), "t 1.0", fill=(150, 155, 170))
    d.text((x0 + 4, y0 - 18), "外框/内容/名称/透明度 —— 各走各的", fill=(170, 180, 200))

    def px(t):
        return x0 + (x1 - x0) * t

    def py(v):
        return y1 - (y1 - y0) * v

    N = 240
    series = [
        ("外框尺寸 (progress)", (lambda t: t), (120, 200, 255)),
        ("内容插值 (pc)", (lambda t: t), (255, 190, 120)),
        ("名称 alpha", (lambda t: name_alpha_current(t)), (140, 255, 170)),
        ("块 alpha", (lambda t: block_alpha(t)), (255, 130, 130)),
        ("面板 alpha", (lambda t: panel_alpha(t)), (200, 140, 255)),
    ]
    for label, fn, col in series:
        pts = [(px(i / N), py(fn(i / N))) for i in range(N + 1)]
        d.line(pts, fill=col, width=2)

    # 标注错配区：名称在 t=0.40 才起步，而外框/面板早已在动
    d.line([(px(0.40), y0), (px(0.40), y1)], fill=(255, 255, 0, 120), width=1)
    d.text((px(0.40) + 4, y0 + 4), "名称 t=0.40 才出现", fill=(255, 255, 120))
    d.line([(px(0.30), y0), (px(0.30), y1)], fill=(120, 120, 120), width=1)
    d.text((px(0.30) + 4, y1 - 40), "交叉淡变 t=0.30 结束", fill=(180, 180, 190))

    ly = y0 + 6
    for label, _, col in series:
        d.text((x1 - 190, ly), label, fill=col)
        ly += 14

    # ---------- 图 B：目标（同一进度 + 弹簧候选） ----------
    x0b, y0b, x1b, y1b = 70, 350, W - 40, 580
    d.text((20, 318), "B. 目标：单一进度驱动全部属性（含弹簧候选）", fill=(210, 225, 255))
    d.line([(x0b, y1b), (x1b, y1b)], fill=(90, 95, 110))
    d.line([(x0b, y0b), (x0b, y1b)], fill=(90, 95, 110))
    d.text((x0b - 55, y0b - 6), "1.0", fill=(150, 155, 170))
    d.text((x0b - 55, y1b - 8), "0.0", fill=(150, 155, 170))
    d.text((x1b - 60, y1b + 5), "t 1.0", fill=(150, 155, 170))

    def pxb(t):
        return x0b + (x1b - x0b) * t

    def pyb(v):
        return y1b - (y1b - y0b) * v

    # 三条对照：现行 bezier / 临界阻尼 ζ=1.0 / 欠阻尼 ζ=0.78
    curves = [
        ("现行 bezier(.4,0,.2,1)（无过冲）", (lambda t: ease_expand(t)), (120, 200, 255)),
        ("弹簧 ζ=1.00 临界阻尼（无过冲）", (lambda t: spring(t, 1.0, 0.030)), (140, 255, 170)),
        ("弹簧 ζ=0.78 欠阻尼（有回弹）", (lambda t: spring(t, 0.78, 0.030)), (255, 190, 120)),
    ]
    for label, fn, col in curves:
        pts = [(pxb(i / N), pyb(fn(i / N))) for i in range(N + 1)]
        d.line(pts, fill=col, width=2)

    # 过冲参考线 y=1.0
    d.line([(x0b, pyb(1.0)), (x1b, pyb(1.0))], fill=(90, 95, 110))
    ly = y0b + 6
    for label, _, col in curves:
        d.text((x1b - 260, ly), label, fill=col)
        ly += 14

    # 关键说明：在 B 里，尺寸/内容/名称/透明度**全部**是这一条曲线的不同映射
    d.text((x0b + 6, y1b - 30),
           "所有属性 = f(同一条曲线)：尺寸=f, 名称 alpha=clamp((f-0.4)/0.26) —— 同相，不再各走各的",
           fill=(200, 210, 230))

    im.save(out)
    print("已写出:", out)
    print()
    print("=== 现状错配点（用于对照实测）===")
    for t in (0.00, 0.20, 0.40, 0.50, 0.60, 0.80, 1.00):
        print("  t=%.2f  外框=%.2f  名称alpha=%.2f  块a=%.2f 面板a=%.2f"
              % (t, t, name_alpha_current(t), block_alpha(t), panel_alpha(t)))
    print()
    print("=== 弹簧候选对照（同一 t 下的取值）===")
    for t in (0.0, 0.1, 0.2, 0.3, 0.5, 0.7, 1.0):
        print("  t=%.1f  bezier=%.3f  临界ζ=1.0: %.3f  欠阻尼ζ=0.78: %.3f"
              % (t, ease_expand(t), spring(t, 1.0, 0.030), spring(t, 0.78, 0.030)))
    return 0


sys.exit(main())
