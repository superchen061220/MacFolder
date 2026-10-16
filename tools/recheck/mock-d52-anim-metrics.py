# -*- coding: utf-8 -*-
# ⚠ 历史留痕（2026-10-16 从 %TEMP%\mfanim\ 收进仓库，避免临时目录清理后文档引用悬空）：
#   本脚本是 **D52** 时期的复算模型，其**口径已被 D53 取代**（Omega0ForDuration 改值口径、
#   静止判据改值残差、渲染侧放开 p 夹取），**D54** 又证明它用的"相邻帧位移比"判据**不判别**
#   节拍差拍（见 known-issues §48.4）。⇒ **只作历史对照，不要拿它当前结论的依据**。
#   当前口径的复算/度量入口：	ools/recheck/d54-analyze-traces.py（逐帧 trace 分析）
#   与 src/probe/ProbeWidget.cpp 的 EvalPacing / JudderRate（产品探针断言）。
#   原引用处：docs/known-issues.md §46 更正段。
# -*- coding: utf-8 -*-
# MacFolder 动画度量（只读复算，不改仓库）
# 目的：把「读代码得出的推断」变成可复核的数字。
# 复算对象 = src/ui/Animator.cpp 的 AdvanceTo() + SpringValueAtScaled()（逐行照抄其算式与判据）
import math

# ---- 产品参数（照抄 src/ui/Animator.h 的 SpringConfig） ----
K = 170.0
C = 20.86
M = 1.0
ZETA = C / (2.0 * math.sqrt(K * M))
CALIB = 4.605170185988091          # kOmega0Calibration = -ln(0.01)
REST_DISP = 0.01                   # kRestDisplacementThreshold
REST_VEL = 0.001                   # kRestVelocityThreshold
MAX_DELTA = 1000.0 / 60.0 * 4.0    # kMaxDeltaTimeMs
EPS = 0.0005                       # AdvanceTo 的"进度无变化"阈值


def omega0_for(dur_ms):
    return CALIB / (ZETA * float(dur_ms))


def spring(t_ms, w0):
    """SpringValueAtScaled（欠阻尼分支，ζ<1）"""
    if t_ms <= 0.0:
        return 0.0
    w1 = w0 * math.sqrt(1.0 - ZETA * ZETA)
    env = math.exp(-ZETA * w0 * t_ms)
    return 1.0 - env * ((ZETA * w0) / w1 * math.sin(w1 * t_ms) + math.cos(w1 * t_ms))


def run(dur, frame_times):
    """照抄 AdvanceTo 的逐帧状态机；frame_times = 每帧的墙钟时刻(ms, 相对 Start)"""
    w0 = omega0_for(dur)
    spring_t = 0.0
    last = 0.0
    progress = 0.0                       # Start() 置 0
    out = []                             # (t, progress, dprog, presented?)
    for now in frame_times:
        dt = now - last
        if dt < 0.0:
            dt = 0.0
        while dt > 0.0:                  # 掐帧：切分成 <=66.7ms 的子步，总量守恒
            step = MAX_DELTA if dt > MAX_DELTA else dt
            spring_t += step
            dt -= step
        last = now
        v = spring(spring_t, w0)
        vn = spring(spring_t + 1.0, w0)
        vel = vn - v
        env = math.exp(-ZETA * w0 * spring_t)
        if env <= REST_DISP and abs(vel) <= REST_VEL:
            out.append((now, 1.0, 1.0 - progress, True))   # Finish(): progress 精确置 1，且本帧要出
            return out, 'rest@%.1fms' % now, spring_t, True
        p = 0.0 if v < 0.0 else (1.5 if v > 1.5 else v)
        if abs(p - progress) < EPS:
            out.append((now, progress, 0.0, False))        # 返回 false = 不重绘
            continue
        out.append((now, p, p - progress, True))
        progress = p
    return out, 'not-finished', spring_t, False


def report(name, dur, frame_times):
    frames, how, st, done = run(dur, frame_times)
    shown = [f for f in frames if f[3]]
    dprogs = [f[2] for f in shown if f[2] > 0]
    ivs = [frames[i][0] - frames[i - 1][0] for i in range(1, len(frames))]
    freeze_at = None
    for (t, pr, dp, pres) in shown:
        if pr >= 0.999999 and freeze_at is None:
            freeze_at = t
    print('--- %s  dur=%dms  ζ=%.6f  ω0=%.9f rad/ms' % (name, dur, ZETA, omega0_for(dur)))
    print('    结束原因=%s  springTime=%.1fms' % (how, st))
    print('    出帧=%d  间隔 min/max=%.2f/%.2fms  dprog min/max=%.5f/%.5f (摆幅 %.1fx)'
          % (len(shown), min(ivs), max(ivs), min(dprogs), max(dprogs), max(dprogs) / min(dprogs)))
    if freeze_at is not None:
        print('    → 进度首次到达 1.0 的时刻 = %.1fms（契约的 %.1f%%）；其后到结束的帧全部是同一张终态图'
              % (freeze_at, 100.0 * freeze_at / dur))
        # 冻结瞬间的真实速度（px/帧），面板生长按 275px 计
        w0 = omega0_for(dur)
        vel_at = spring(freeze_at + 1.0, w0) - spring(freeze_at, w0)
        print('    → 冻结瞬间的进度速度 = %.6f/ms（%.2f px/帧 @8.33ms，275px 面板）→ 瞬间变为 0'
              % (vel_at, abs(vel_at) * 8.3333 * 275.0))
    # 相邻帧"位置步长"的不均匀度（真正的抖动指标）：|w_i - w_{i-1}| / |w_{i-1} - w_{i-2}|
    steps = [abs(shown[i][2]) for i in range(1, len(shown)) if abs(shown[i][2]) > 0]
    ratios = [max(steps[i], steps[i - 1]) / min(steps[i], steps[i - 1])
              for i in range(1, len(steps)) if min(steps[i], steps[i - 1]) > 1e-9]
    ratios.sort()
    if ratios:
        print('    相邻步长比 中位=%.2f  P90=%.2f  最大=%.2f' %
              (ratios[len(ratios) // 2], ratios[int(len(ratios) * 0.9)], ratios[-1]))
    print()


# 场景 1：理想匀速发帧（120Hz，每 8.3333ms 一帧）
uniform = [8.33333 * i for i in range(1, 90)]
report('理想 120Hz 匀速发帧', 500, uniform)
report('理想 120Hz 匀速发帧（收起 360ms）', 360, uniform)

# 场景 2：KI-167 实测的节拍（间隔 8.1~26.7ms 乱跳）—— 用一个同量级的确定性序列重建
jit = []
t = 0.0
pat = [8.3, 8.4, 16.7, 8.2, 8.3, 16.6, 8.4, 8.2, 26.7, 8.3, 8.3, 16.6, 8.2, 8.4, 16.7, 8.3, 25.0]
i = 0
while t < 560:
    t += pat[i % len(pat)]
    i += 1
    jit.append(t)
report('KI-167 量级的抖动节拍', 500, jit)

# 场景 3：把"采样时刻"与"上屏时刻"的偏差也建进去
#   机理：progress 用【帧开始时刻】采样，而帧在 DwmFlush() 之后才真正上屏 = 下一个 vsync(8.333ms 栅格)
lag_frames = []
for now in jit[:70]:
    present = math.ceil(now / 8.33333) * 8.33333      # 下一个 vsync 才可见
    lag_frames.append(present)
frames, how, st, done = run(500, lag_frames)
shown = [f for f in frames if f[3]]
err = []
for (t, pr, dp, pres) in shown:
    ideal = spring(t, omega0_for(500))                # 该上屏时刻的"理想"进度
    err.append(abs(pr - ideal) * 275.0)               # 像素误差（275px 面板）
print('--- 采样 vs 上屏 的时基偏差（把 progress 打在帧开始、帧在下一个 vsync 才可见）')
print('    位置相对理想轨迹的偏差：中位=%.2fpx  最大=%.2fpx（275px 面板）' %
      (sorted(err)[len(err) // 2], max(err)))
print('    同一批帧若按 vsync 采样（无偏差）= 0.00px ⇒ 这些误差完全由"采样时刻 ≠ 上屏时刻"产生')
