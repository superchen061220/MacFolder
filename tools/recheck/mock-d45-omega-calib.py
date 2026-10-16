# D45：弹簧 ω₀ 标定的正确口径 —— 用**包络**而不是瞬时残差。
#
# ⚠⚠ 2026-10-16（D53）**本文件的口径已被取代，保留为历史留痕**：
#   包络口径只保证"振幅衰减到 1%"，**不保证值到 1%** —— 实测 ζ=0.8 时 `y(dur) = 1.0136`
#   （残差 2.45px @275px 面板），而 ζ<1 的弹簧在 72.3% 契约时长就穿过 1，
#   渲染侧把它夹成终态 ⇒ **运动在 72% 处硬停**（逐帧图 sha256 实测：展开 7 帧、收起 6/22 帧逐字节等于终态）。
#   现行口径 = **值口径**：让值恰好在 dur 处落 1（见 `src/ui/Animator.h` 的 Omega0ForDuration、
#   复检用 `tools/recheck/mock-d53-shape.py`）。本文件的包络推导**仍然正确**（它解决了 KI-153
#   的"提前停"），只是不再作为标定口径 —— 留着是为了让"为什么改过三次"可复核。
#
# 问题（实测）：D42 把 ζ 从 0.997 调到 0.80（欠阻尼）后，
#   `kOmega0Calibration = 6.6384` 这个常数就**不再成立**了 ——
#   它解的是**临界阻尼**下 `e^(−x)(1+x) = 0.01`（残差单调衰减到 1%）。
#   欠阻尼下弹簧会**穿过 1 来回振荡**：
#     · 过零点处 瞬时残差 = 0（很小），
#     · 极值点处 速度 = 0（很小），
#   于是"残差 ≤ 1% 且 速度 ≤ 0.001"这两个条件**在 ~62% 契约时长处就被满足** ⇒ 动画提前停。
#   实测：展开 312ms（契约 500ms）、收起 228ms（契约 360ms），都只有契约的 ~62%。
#
# 正确口径：阻尼振荡"还剩多少没安定"由**包络**度量（不是瞬时值）。
#   包络 env(t) = e^(−ζω₀t)；令 env(dur) = 位移阈值(0.01)
#   ⇒ ζω₀·dur = −ln(0.01) = 4.605170186
#   ⇒ ω₀ = 4.605170186 / (ζ · dur)
#   这样**任何 ζ** 下都在 dur 处恰好安定 —— 标定与 ζ 解耦，且与振荡相位无关。
import math

THRESH = 0.01
DECAY = -math.log(THRESH)
ZETA = 0.80


def spring(t_ms, dur_ms, zeta=ZETA):
    omega0 = DECAY / (zeta * dur_ms)
    if zeta < 1.0:
        omega1 = omega0 * math.sqrt(1.0 - zeta * zeta)
        env = math.exp(-zeta * omega0 * t_ms)
        return 1.0 - env * (zeta * omega0 / omega1 * math.sin(omega1 * t_ms) +
                            math.cos(omega1 * t_ms))
    env = math.exp(-omega0 * t_ms)
    return 1.0 - env * (1.0 + omega0 * t_ms)


print("=== 标定常数 ===")
print("  位移阈值            = %.4f" % THRESH)
print("  −ln(阈值) = 包络衰减指数 = %.9f   <== 新的 kOmega0Calibration" % DECAY)
print()
print("=== 各 ζ 下「包络=1%」所需 ω₀（dur=500ms）===")
for z in (0.6, 0.7, 0.7971, 0.8, 0.9, 1.0):
    w = DECAY / (z * 500.0)
    env = math.exp(-z * w * 500.0)
    print("  ζ=%.4f  ω₀=%.9f  包络(500ms)=%.6f" % (z, w, env))
print()
print("=== 包络口径 ⇒ 各契约时长下的 ω₀ ===")
for dur in (220, 360, 500):
    w = DECAY / (ZETA * dur)
    print("  dur=%dms  ω₀=%.9f  包络(dur)=%.6f" % (dur, w, math.exp(-ZETA * w * dur)))
print()
print("=== 静止判据：包络 vs 瞬时残差「首次同时满足」的时刻 ===")
for dur in (360, 500):
    w = DECAY / (ZETA * dur)
    om1 = w * math.sqrt(1 - ZETA * ZETA)
    # 旧口径：|1-v| <= 0.01 且 |dv| <= 0.001（Δv over 1ms）
    old_stop = None
    new_stop = None
    for i in range(0, int(dur * 3)):
        t = float(i)
        v = spring(t, dur)
        vn = spring(t + 1.0, dur)
        if old_stop is None and abs(1 - v) <= THRESH and abs(vn - v) <= 0.001:
            old_stop = t
        if new_stop is None and math.exp(-ZETA * w * t) <= THRESH:
            new_stop = t
    print("  dur=%dms：旧口径首停=%sms（%.2fx）  新口径(包络)首停=%sms（%.2fx）"
          % (dur, old_stop, old_stop / dur, new_stop, new_stop / dur))
print()
print("=== 探针期望值（新 ω₀；真实路径 @ x = t/dur）===")
cases = [("展开", 500, 0.2), ("展开", 500, 0.4), ("展开", 500, 0.6), ("展开", 500, 0.8),
         ("收起", 360, 0.5), ("翻页", 220, 0.2), ("翻页", 220, 0.5)]
for nm, dur, x in cases:
    print("  %-4s dur=%3d x=%.1f  want=%.6f" % (nm, dur, x, spring(x * dur, dur)))
print()
print("=== 过冲峰值（ζ=0.80, dur=500）===")
best = (0.0, 0.0)
for i in range(0, 4001):
    t = i * 0.25
    v = spring(t, 500.0)
    if v > best[0]:
        best = (v, t)
print("  峰值=%.6f @ %.1fms" % best)
print("  收敛检查 t=3000ms: %.9f" % spring(3000.0, 500.0))
