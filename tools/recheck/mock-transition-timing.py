# 「缓慢缩放」过渡的候选时序对照（改产品代码**之前**的确认图 / 数表）。
#
# 为什么必须先出这张图（项目已固化的惯例，来自 KI-110/111/114 的教训）：
#   过渡的"形态"包括**随时间的形态**。仅凭"300ms 还是 500ms"这种字眼无法判断观感 ——
#   同一个贝塞尔在不同时长下的"前中后段各走了多少"差别极大，必须把
#   **t 时刻画面上是第几帧**摆出来，人眼才能选。
#
# 帧的来源 = **真实渲染器**产出的形变帧（p=0/.05/.10/.15/.20/.25/.30/.50/.75/1），
#   本脚本按"该方案在 t 时刻的进度"**就近取帧** ⇒ 图上是真画面，不是示意画。
#
# 用法：& $py -X utf8 tools/recheck/mock-transition-timing.py <帧目录1> [帧目录2] ... --out <png>
import sys, os, glob
from PIL import Image, ImageDraw

# (名称, 时长ms, x1,y1,x2,y2, 说明)
VARIANTS = [
    ('A 现状 300ms', 300, 0.16, 1.0, 0.30, 1.0, 'cubic-bezier(.16,1,.3,1) 前段极快'),
    ('B 450ms 同形态', 450, 0.16, 1.0, 0.30, 1.0, '同曲线拉长 1.5x'),
    ('C 500ms 柔和', 500, 0.40, 0.0, 0.20, 1.0, 'Material standard：先缓后匀'),
    ('D 600ms 最慢', 600, 0.33, 0.0, 0.15, 1.0, '更慢更柔（"缓慢铺开"）'),
]
TIMES = [0, 100, 200, 300, 400, 500, 600]
KS = 1e-9


def bez_axis(p1, p2, t):
    c = 3.0 * p1
    b = 3.0 * (p2 - p1) - c
    a = 1.0 - c - b
    return ((a * t + b) * t + c) * t


def ease(x, x1, y1, x2, y2):
    """与产品 Animator::EaseWith 同一算法：对 x 反解参数 t，再取 y。"""
    if x <= 0:
        return 0.0
    if x >= 1:
        return 1.0
    t = x
    ok = False
    for _ in range(8):
        fx = bez_axis(x1, x2, t) - x
        if abs(fx) < KS:
            ok = True
            break
        d = 3.0 * (1.0 - 3.0 * x1 + 3.0 * x2 - 1.0) * 0  # 占位（下面用通用导数）
        c = 3.0 * x1
        b = 3.0 * (x2 - x1) - c
        a = 1.0 - c - b
        d = (3.0 * a * t + 2.0 * b) * t + c
        if abs(d) < 1e-12:
            break
        nt = t - fx / d
        if not (0.0 <= nt <= 1.0):
            break
        t = nt
    if not ok:
        lo, hi = 0.0, 1.0
        t = 0.5
        for _ in range(64):
            cur = bez_axis(x1, x2, t)
            if abs(cur - x) < KS:
                break
            if cur < x:
                lo = t
            else:
                hi = t
            t = 0.5 * (lo + hi)
    return bez_axis(y1, y2, t)


def frames(dirs):
    """收集 (progress, path)，按 progress 升序。"""
    out = []
    for d in dirs:
        for f in glob.glob(os.path.join(d, '*.png')):
            n = os.path.basename(f)
            p = None
            if n.startswith('after-morph-p') and n.endswith('.png'):
                p = int(n[len('after-morph-p'):-4]) / 100.0
            elif n.startswith('anim-lp-') and n.endswith('.png'):
                p = int(n[len('anim-lp-'):-4]) / 100.0
            if p is not None:
                out.append((p, f))
    return sorted(out)


def nearest(fs, p):
    return min(fs, key=lambda t: abs(t[0] - p))


def main():
    argv = sys.argv[1:]
    out = 'transition-timing.png'
    if '--out' in argv:
        i = argv.index('--out')
        out = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    dirs = argv
    fs = frames(dirs)
    if not fs:
        print('NO FRAMES in', dirs)
        return 2

    print('可用帧（按进度）：', ' '.join('%.2f' % p for p, _ in fs))
    print()
    print('t(ms) 上的**进度**（1.00 = 已到终态）：')
    head = 't(ms)   ' + ''.join('%8d' % t for t in TIMES)
    print(head)
    for name, dur, x1, y1, x2, y2, note in VARIANTS:
        row = '%-14s' % name
        for t in TIMES:
            v = ease(t / dur, x1, y1, x2, y2) if t < dur else 1.0
            row += '%8.2f' % v
        print(row + '   ' + note)

    # ---- 出图：每行一个方案，每列一个 wall-clock 时刻；格内是"该方案此刻应显示的帧" ----
    cell, pad, lab = 200, 12, 26
    heads = 74
    W = heads + len(TIMES) * (cell + pad) + pad
    H = 34 + len(VARIANTS) * (lab + cell + pad) + pad + 24
    canvas = Image.new('RGB', (W, H), (24, 26, 32))
    d = ImageDraw.Draw(canvas)
    d.text((pad, 10), '「缓慢缩放」候选时序：每格 = 该方案在 t 时刻画面上应显示的帧（真实渲染器产出，就近取帧）',
           fill=(232, 234, 240))
    for c, t in enumerate(TIMES):
        d.text((heads + c * (cell + pad) + 2, 22), 't=%dms' % t, fill=(180, 190, 210))
    y = 34
    for name, dur, x1, y1, x2, y2, note in VARIANTS:
        d.text((pad, y + 4), name, fill=(255, 214, 120))
        d.text((pad, y + 16), '%dms' % dur, fill=(150, 160, 180))
        y += lab
        for c, t in enumerate(TIMES):
            p = ease(t / dur, x1, y1, x2, y2) if t < dur else 1.0
            fp, path = nearest(fs, p)
            im = Image.open(path).convert('RGBA')
            if im.width > cell:
                im = im.resize((cell, max(1, int(im.height * cell / im.width))), Image.LANCZOS)
            x = heads + c * (cell + pad)
            base = Image.new('RGBA', (cell, cell), (208, 210, 216, 255))
            base.alpha_composite(im, (0, cell - im.height))   # 底部对齐（窗口从上/中心长出来）
            canvas.paste(base.convert('RGB'), (x, y))
            d.rectangle([x - 1, y - 1, x + cell, y + cell], outline=(70, 76, 92))
            d.text((x + 3, y + 3), 'p=%.2f' % fp, fill=(90, 96, 112))
        y += cell + pad
    d.text((pad, H - 20),
           '读法：同一列 = 同一时刻。A 在 t=100ms 已经几乎铺完；D 到 t=300ms 才走完一半 ⇒ 这才叫"缓慢"。',
           fill=(180, 190, 210))
    canvas.save(out)
    print()
    print('OK', out, canvas.size)
    return 0


sys.exit(main())
