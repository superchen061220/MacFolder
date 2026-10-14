# MacFolder · 缓动曲线量测（展开动画优化调研用；只读诊断）
#
# 回答两个问题（本机可算，不依赖外部资料）：
#   ① `cubic-bezier(0.16, 1, 0.3, 1)` 到底会不会 **过冲 > 1**（即"真弹簧/有回弹"）？
#   ② 它与当前实现用的 `easeOutCubic = 1-(1-t)^3` 在 0..1 上差多少？
#
# 实现按 CSS Easing Level 1 的标准做法：对 x 用牛顿迭代求参数 u，再求 y。
# 用法：<bundled py> -X utf8 tools/recheck/measure-easing.py
import sys


def bezier_axis(p1, p2, u):
    """三次贝塞尔在某个轴上的值：P0=0、P3=1，控制点 p1/p2。"""
    v = 1.0 - u
    return 3.0 * v * v * u * p1 + 3.0 * v * u * u * p2 + u * u * u


def bezier_axis_deriv(p1, p2, u):
    v = 1.0 - u
    return 3.0 * v * v * p1 + 6.0 * v * u * (p2 - p1) + 3.0 * u * u * (1.0 - p2)


def solve_y_for_x(x1, y1, x2, y2, x, eps=1e-7, max_iter=64):
    """给定 x（时间进度），求 cubic-bezier(x1,y1,x2,y2) 的 y（缓动值）。"""
    if x <= 0.0:
        return 0.0
    if x >= 1.0:
        return 1.0
    u = x  # 初值
    for _ in range(max_iter):
        fx = bezier_axis(x1, x2, u) - x
        if abs(fx) < eps:
            return bezier_axis(y1, y2, u)
        d = bezier_axis_deriv(x1, x2, u)
        if abs(d) < 1e-12:
            break
        u -= fx / d
        if u < 0.0:
            u = 0.0
        elif u > 1.0:
            u = 1.0
    # 牛顿不收敛时退回二分（保证有值）
    lo, hi = 0.0, 1.0
    for _ in range(80):
        mid = (lo + hi) / 2.0
        if bezier_axis(x1, x2, mid) < x:
            lo = mid
        else:
            hi = mid
    return bezier_axis(y1, y2, (lo + hi) / 2.0)


def ease_out_cubic(t):
    u = 1.0 - t
    return 1.0 - u * u * u


def main():
    x1, y1, x2, y2 = 0.16, 1.0, 0.3, 1.0   # UI-v4 §4 展开曲线
    print(f"# cubic-bezier({x1}, {y1}, {x2}, {y2})  vs  easeOutCubic 1-(1-t)^3")
    print()

    # ---- ① 单调性 / 过冲判定：扫描参数 u（曲线本身的参数） ----
    print("## ① 是否过冲（扫描曲线参数 u，看 y 的最大值）")
    y_max, y_min, u_at_max = -1e9, 1e9, None
    for i in range(0, 100001):
        u = i / 100000.0
        y = bezier_axis(y1, y2, u)
        if y > y_max:
            y_max, u_at_max = y, u
        y_min = min(y_min, y)
    print(f"   y 最大值 = {y_max:.6f}  (出现在 u={u_at_max:.4f})")
    print(f"   y 最小值 = {y_min:.6f}")
    print("   → " + ("**无过冲**：曲线全程 ≤ 1.0，是纯缓出（不是有回弹的弹簧）"
                     if y_max <= 1.0 + 1e-9 else "**有过冲**：会超过 1.0，具备回弹观感"))

    # ---- ② 两条曲线逐点对比 ----
    print()
    print("## ② 逐点对比（x = 时间进度）")
    print("   x        bezier      easeOutCubic   差值(bezier-cubic)")
    xs = [0.0, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0]
    max_diff, x_at = 0.0, 0.0
    for x in xs:
        b = solve_y_for_x(x1, y1, x2, y2, x)
        c = ease_out_cubic(x)
        d = b - c
        if abs(d) > max_diff:
            max_diff, x_at = abs(d), x
        print(f"   {x:<8.1f} {b:<11.6f} {c:<14.6f} {d:+.6f}")
    print()
    print(f"   最大差值 = {max_diff:.6f}（出现在 x={x_at:.1f}）")

    # ---- ③ 更密的扫描：最大差值位置 ----
    print()
    print("## ③ 密集扫描（步长 0.01）求最大差值")
    max_diff, x_at = 0.0, 0.0
    for i in range(0, 101):
        x = i / 100.0
        d = solve_y_for_x(x1, y1, x2, y2, x) - ease_out_cubic(x)
        if abs(d) > max_diff:
            max_diff, x_at = abs(d), x
    print(f"   最大 |差值| = {max_diff:.6f}  @ x={x_at:.2f}"
          f"  ⇒ 该处进度差约 {max_diff * 100:.2f}%（{max_diff * 300:.1f}ms / 300ms 总时长）")

    # ---- ④ 两个曲线"达到 90%/99% 进度"所需时间 ----
    print()
    print("## ④ 到达指定进度所需时间（展开总时长 300ms）")

    def time_to(curve, target, dur):
        for i in range(0, 100001):
            x = i / 100000.0
            if curve(x) >= target:
                return x * dur
        return dur

    bez = lambda x: solve_y_for_x(x1, y1, x2, y2, x)
    for target in (0.5, 0.9, 0.95, 0.99, 0.999):
        tb = time_to(bez, target, 300.0)
        tc = time_to(ease_out_cubic, target, 300.0)
        print(f"   进度 {target:<6} → bezier {tb:6.1f}ms   easeOutCubic {tc:6.1f}ms   "
              f"差 {tb - tc:+6.1f}ms")
    return 0


if __name__ == "__main__":
    sys.exit(main())
