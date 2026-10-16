# -*- coding: utf-8 -*-
# D54 证据分析：把逐帧样本里的「长间隔」分成两类 ——
#   · 判为**抖动**：间隔 > 1.5 个刷新周期 **且** 这段里画面确实在动（位移 >= 可见阈值）
#   · 判为**停顿**：间隔长但位移是亚像素（过冲顶点 / 收尾沉降）—— 画面本来就没变，不是抖动
#
# 为什么需要它（KI-175 的证据）：D54 第二版判据是"长间隔占比"，结果**修好的版本自己也红**
#   （控制组 10~12%）。用本脚本看探针落盘的逐帧 trace 才看清：那些长间隔全在**画面本来就不动**
#   的地方（过冲顶点 progress≈1.0145 速度≈0；收尾 progress≈1.0000~1.0015 每帧位移 <0.5px，
#   `Animator::AdvanceTo` 按契约"无实质变化不重绘"）。⇒ 判据定稿为
#   `抖动率 = (间隔 >1.5×刷新 ∧ 位移 >= 可见阈值) / 可见运动样本`。
#
# 用法（目录与文件都接受）：
#   python tools/recheck/d54-analyze-traces.py <目录...>        # 取目录下 d54-trace-*.txt
#   python tools/recheck/d54-analyze-traces.py <trace 文件...>  # 或直接点名文件（支持通配）
# 复核已提交的证据（PowerShell 里给通配加引号，交给 python 展开）：
#   python tools/recheck/d54-analyze-traces.py "docs/evidence/D54F-trace-expand-ctl-*.txt"
import glob
import io
import os
import sys

PERIOD = 8.34          # 本机实测 DWM 合成刷新周期（ms；本机 120Hz）。换机器请按实测改。
VIS = 0.0015           # 可见位移阈值（进度；≈0.41px @275px 面板）


def load(path):
    rows = []
    for line in io.open(path, encoding='utf-8'):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        p = line.split()
        rows.append((int(p[0]), float(p[1]), float(p[2])))
    return rows


def analyze(path):
    rows = load(path)
    jud, pause = [], []
    for k in range(1, len(rows)):
        iv = rows[k][1]
        dd = abs(rows[k][2] - rows[k - 1][2])
        if iv > 1.5 * PERIOD:
            (jud if dd >= VIS else pause).append((rows[k][0], round(iv, 1), round(dd, 4)))
    print('  %-34s n=%2d  抖动=%d %s  停顿=%d' %
          (os.path.basename(path), len(rows), len(jud), jud, len(pause)))
    return len(rows), len(jud), len(pause)


def main(args):
    if not args:
        print('用法: d54-analyze-traces.py <目录或 trace 文件...>')
        return 2
    tot_j = tot_p = tot_n = 0
    for a in args:
        if os.path.isdir(a):
            print('== %s' % os.path.basename(a))
            for path in sorted(glob.glob(os.path.join(a, 'd54-trace-*.txt'))):
                n, j, p = analyze(path)
                tot_n += n; tot_j += j; tot_p += p
        else:
            for path in sorted(glob.glob(a)) or [a]:
                n, j, p = analyze(path)
                tot_n += n; tot_j += j; tot_p += p
    print('  小计：样本 %d，判为抖动 %d（%.1f%%），判为亚像素停顿 %d' %
          (tot_n, tot_j, 100.0 * tot_j / max(1, tot_n), tot_p))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
