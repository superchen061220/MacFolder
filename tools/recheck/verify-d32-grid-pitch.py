# D32 复核：从**真渲染帧**里量出"条目格距"，与桌面格步逐像素比对。
#
# 为什么要单独量一遍渲染结果（而不是只信探针报的 layout.cells）：
#   断言读的是 **LayoutEngine 的输出**；而用户看到的是 **Renderer 画出来的像素**。
#   两者之间还有一段（cell → 图标偏移 → 名称）——"布局对了但画歪了"是有先例的
#   （KI-128 那轮的"两趟尺寸差"就是布局对、渲染错）。
#
# 做法：条形码式投影。图标是**彩色/高饱和**的，面板玻璃是灰白低饱和 ⇒ 用"饱和度 > 阈值"
#   逐行/逐列求投影，得到每一行/列图标的像素带；带中心的间距就是实际格距。
#
# 用法：& $py -X utf8 tools/recheck/verify-d32-grid-pitch.py <展开帧png> [格步X] [格步Y] [输出png]
#   给了第 4 个参数时，额外输出一张"叠上桌面格线"的核对图（黄线 = 格边界，青线 = 格中心）。
import sys
from PIL import Image, ImageDraw


def sat_profile(img, thresh=40):
    """返回 (每列饱和像素数, 每行饱和像素数)。饱和 = max-min 通道差。"""
    px = img.convert('RGB').load()
    w, h = img.size
    col = [0] * w
    row = [0] * h
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            if max(r, g, b) - min(r, g, b) > thresh:
                col[x] += 1
                row[y] += 1
    return col, row


def bands(profile, lo=3):
    """把 1D 投影切成一串连续非零带，返回 [(start, end, center)]。"""
    out = []
    s = None
    for i, v in enumerate(profile):
        if v >= lo and s is None:
            s = i
        elif v < lo and s is not None:
            out.append((s, i - 1, (s + i - 1) / 2.0))
            s = None
    if s is not None:
        out.append((s, len(profile) - 1, (s + len(profile) - 1) / 2.0))
    return out


def main():
    src = sys.argv[1]
    stepx = int(sys.argv[2]) if len(sys.argv) > 2 else 95
    stepy = int(sys.argv[3]) if len(sys.argv) > 3 else 128
    img = Image.open(src)
    colp, rowp = sat_profile(img)
    cb = bands(colp)
    rb = bands(rowp)
    print('image=%dx%d  期望格步=%dx%d' % (img.size[0], img.size[1], stepx, stepy))
    print('列带(图标横向像素带): ' + ' '.join('[%d..%d]c=%.1f' % b for b in cb))
    print('行带(图标纵向像素带): ' + ' '.join('[%d..%d]c=%.1f' % b for b in rb))

    def pitches(bs, exp, axis):
        ok = True
        if len(bs) < 2:
            print('%s：只量到 %d 个带，**无法**判格距（夹具不成立）' % (axis, len(bs)))
            return False
        for i in range(1, len(bs)):
            d = bs[i][2] - bs[i - 1][2]
            good = abs(d - exp) <= 1.5
            ok = ok and good
            print('%s 相邻带中心距 %d→%d = %.1fpx（期望 %d，容差 ±1.5）%s'
                  % (axis, i - 1, i, d, exp, 'OK' if good else 'FAIL'))
        return ok

    okc = pitches(cb, stepx, '横向')
    okr = pitches(rb, stepy, '纵向')
    # 反证：若按**旧契约 pitch**（125px 方格）量，必须量不上
    print('反证：实际横向距 %.1fpx vs 旧契约 pitch 125px ⇒ %s'
          % ((cb[1][2] - cb[0][2]) if len(cb) >= 2 else -1,
             '不同（证明不是旧布局）' if len(cb) >= 2 and abs((cb[1][2] - cb[0][2]) - 125) > 1.5 else '**相同 —— 可疑**'))

    # ---- 可选：叠格线出核对图（D32 的"目视确认件"）----
    if len(sys.argv) > 4:
        out = sys.argv[4]
        # 格边界 = 图标带起点 − 图标在该格内的偏移。
        #   ⚠ 块在格内是"水平居中 + **贴顶**"（桌面口径），不是一律居中：纵向用居中反推会得到假边距。
        #   ⚠ 块宽从饱和带量出来会**偏小**（图标边缘的抗锯齿像素饱和度低，被阈值滤掉，实测 55 vs 60）
        #     ⇒ offx 会偏 2~3px。这是**量测的已知偏差**，不是布局问题；格距判据只看带**中心距**，
        #     与这个偏移无关（偏移对所有带相同，相减即抵消）。
        block = cb[0][1] - cb[0][0] + 1
        offx = (stepx - block) // 2
        offy = 7   # 块顶 → 格顶的绘制偏移（Renderer 的 6 DIP 常量，实测 7px）
        mx = min(b[0] for b in cb) - offx
        my = min(b[0] for b in rb) - offy
        vis = img.convert('RGBA').copy()
        d = ImageDraw.Draw(vis)
        for c in range(4):                       # 列格边界（0..3）
            x = mx + c * stepx
            d.line([(x, 0), (x, vis.height)], fill=(255, 214, 120, 200), width=1)
        for r in range(4):                       # 行格边界（0..3）
            y = my + r * stepy
            d.line([(0, y), (vis.width, y)], fill=(255, 214, 120, 200), width=1)
        for i, b in enumerate(cb):               # 格中心竖线（青）
            d.line([(b[2], 0), (b[2], vis.height)], fill=(120, 230, 255, 150), width=1)
        for i, b in enumerate(rb):               # 格中心横线（青）
            d.line([(0, b[2]), (vis.width, b[2])], fill=(120, 230, 255, 150), width=1)
        base = Image.new('RGBA', vis.size, (208, 210, 216, 255))
        base.alpha_composite(vis)
        base.convert('RGB').save(out)
        print('核对图已写出: %s（黄线=格边界 起点(%d,%d) 步距%dx%d；青线=格中心）'
              % (out, mx, my, stepx, stepy))
        print('格边距反推: Mx≈%d（量测，块宽取到 %dpx 时偏小 2~3px）My≈%d —— 引擎报的是 20/34'
              % (mx, block, my))
    print('结论: %s' % ('PASS（渲染格距 == 桌面格步）' if (okc and okr) else 'FAIL'))
    return 0 if (okc and okr) else 2


sys.exit(main())
