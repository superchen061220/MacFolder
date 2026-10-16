# D42 改码前确认件：弹簧阻尼比 ζ 的**过冲量**对照（用户：先继续复刻苹果的效果）。
#
# 背景：D41 已把驱动换成弹簧（照搬 wobble/rebound 的解析解），但**默认 ζ≈0.997**
#   ⇒ 临界阻尼 ⇒ **无过冲** ⇒ 观感上仍是"平滑停止"，拿不到 iOS 那种"轻微冲过头再稳住"。
#   苹果（UIKit/SwiftUI）常见区间：ζ ≈ 0.7~0.9（欠阻尼，有 1~2 次可见回弹）。
#
# 本件画"不同 ζ 下容器尺寸随时间的归一化曲线"，并标出过冲峰值，
#   供选一个 ζ 作为产品默认（改码前的用户确认件，符合本项目惯例）。
#
# 用法：& $py -X utf8 tools/recheck/mock-d42-spring-zeta.py <输出png>
import math
import sys

from PIL import Image, ImageDraw

W, H = 1000, 520
DUR = 500.0            # 展开时长（ms），用于标定 ω₀
CALIB = 6.6384         # D41 标定常数：解 e^-x(1+x)=0.01

ZETAS = [
    (0.60, (255, 150, 150)),
    (0.70, (255, 200, 120)),
    (0.80, (150, 255, 170)),
    (0.90, (140, 210, 255)),
    (0.997, (190, 190, 200)),
]


def omega0_for(dur):
    return CALIB / dur


def spring(t_ms, zeta, w0):
    if t_ms <= 0:
        return 0.0
    if zeta < 1.0:
        w1 = w0 * math.sqrt(1.0 - zeta * zeta)
        env = math.exp(-zeta * w0 * t_ms)
        return 1.0 - env * (zeta * w0 / w1 * math.sin(w1 * t_ms) + math.cos(w1 * t_ms))
    env = math.exp(-w0 * t_ms)
    return 1.0 - env * (1.0 + w0 * t_ms)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "docs/evidence/D42-spring-zeta-20261016.png"
    im = Image.new("RGB", (W, H), (26, 28, 34))
    d = ImageDraw.Draw(im)

    x0, y0, x1, y1 = 80, 60, W - 220, H - 70
    d.text((20, 18), "D42 弹簧阻尼比 ζ 对照（横轴 = 时间 ms；纵轴 = 归一化尺寸）", fill=(215, 228, 255))

    # 轴
    d.line([(x0, y1), (x1, y1)], fill=(95, 100, 115))
    d.line([(x0, y0), (x0, y1)], fill=(95, 100, 115))
    for ms in (0, 125, 250, 375, 500, 625):
        px = x0 + (x1 - x0) * (ms / 750.0)
        d.line([(px, y1), (px, y1 + 4)], fill=(95, 100, 115))
        d.text((px - 12, y1 + 6), str(ms), fill=(150, 155, 170))

    def py(v):
        # 纵轴 0..1.12（给过冲留空间）
        return y1 - (y1 - y0) * (v / 1.12)

    # 1.0 参考线
    d.line([(x0, py(1.0)), (x1, py(1.0))], fill=(110, 115, 130))
    d.text((x0 - 46, py(1.0) - 6), "1.00", fill=(150, 155, 170))
    d.text((x0 - 46, py(0.0) - 6), "0.00", fill=(150, 155, 170))

    w0 = omega0_for(DUR)
    N = 700
    rows = []
    for zeta, col in ZETAS:
        pts = []
        peak = 0.0
        peak_at = 0
        for i in range(N + 1):
            ms = 750.0 * i / N
            v = spring(ms, zeta, w0)
            if v > peak:
                peak, peak_at = v, ms
            pts.append((x0 + (x1 - x0) * (ms / 750.0), py(v)))
        d.line(pts, fill=col, width=2)
        rows.append((zeta, peak, peak_at, col))

    # 图例 + 过冲量
    ly = y0 + 4
    for zeta, peak, peak_at, col in rows:
        ov = (peak - 1.0) * 100.0
        txt = "ζ=%.3f  峰值 %.4f (+%.2f%%) @ %dms" % (zeta, peak, ov, int(peak_at))
        d.text((x1 + 12, ly), txt, fill=col)
        ly += 18

    d.text((x0 + 8, y1 - 46),
           "苹果 UIKit/SwiftUI 常见 ζ≈0.7~0.9（欠阻尼，1~2 次可见回弹）；ζ≥1 无过冲",
           fill=(200, 210, 230))
    d.text((x0 + 8, y1 - 30),
           "产品当前默认 ζ≈0.997 ⇒ 曲线几乎与 ζ=1 重合 ⇒ 观感仍是'平滑停止'",
           fill=(200, 210, 230))

    im.save(out)
    print("已写出:", out)
    print()
    print("ζ 与过冲（ω₀ 由 500ms 标定）")
    print("%-8s %-12s %-10s %s" % ("zeta", "峰值", "过冲", "峰值时刻"))
    for zeta, peak, peak_at, _ in rows:
        print("%-8.3f %-12.5f %-10s %dms" % (zeta, peak, "+%.2f%%" % ((peak - 1) * 100), peak_at))
    return 0


sys.exit(main())
