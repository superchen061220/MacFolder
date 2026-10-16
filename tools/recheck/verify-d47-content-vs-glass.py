# D46 核心量测：**玻璃容器(外框) vs 内容(图标∪白字)** —— 内容是否跑出容器。
#
# 用户：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」
#   ⇒ 这里的"外框"是**看得见的玻璃容器**，不是窗口矩形。
#     （窗口矩形只是渲染面；内容出不了窗口，但完全可能跑出玻璃面板 —— 目视就是"图标戳出框外"。）
#
# 三类像素要分清：
#   · 玻璃容器：**低饱和**的深/浅灰（(max-min) 小）且 alpha > 20 —— 含 1px 亮边
#   · 图标：**高饱和**（max-min > 60）且 alpha > 60
#   · 白字：近白（R,G,B ≥ 248）且 alpha > 200
# 内容 = 图标 ∪ 白字；外框 = 玻璃容器包围盒。
#
# 用法：& $py -X utf8 tools/recheck/verify-d47-content-vs-glass.py <帧目录> <前缀>
import os
import sys

from PIL import Image


def classify(path):
    im = Image.open(path).convert("RGBA")
    px = im.load()
    w, h = im.size
    glass = [w, h, -1, -1]
    content = [w, h, -1, -1]
    gn = cn = 0
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a <= 20:
                continue
            mx = max(r, g, b)
            mn = min(r, g, b)
            is_content = ((a > 60 and (mx - mn) > 60) or
                          (a > 200 and r >= 248 and g >= 248 and b >= 248))
            if is_content:
                cn += 1
                content[0] = min(content[0], x); content[1] = min(content[1], y)
                content[2] = max(content[2], x); content[3] = max(content[3], y)
            else:
                gn += 1
                glass[0] = min(glass[0], x); glass[1] = min(glass[1], y)
                glass[2] = max(glass[2], x); glass[3] = max(glass[3], y)
    return (w, h, glass, gn, content, cn)


def main():
    d = sys.argv[1]
    prefix = sys.argv[2]
    files = sorted(f for f in os.listdir(d)
                   if f.startswith(prefix) and f.endswith(".png"))
    if not files:
        print("没有匹配 %s* 的帧" % prefix)
        return 2
    print("=== %s* 共 %d 帧：内容 vs 玻璃容器 ===" % (prefix, len(files)))
    print("%-24s %-9s %-24s %-24s %s"
          % ("frame", "画布", "玻璃容器 bbox", "内容 bbox", "内容越出容器(px)"))
    worst = None
    over = 0
    for f in files:
        w, h, gl, gn, ct, cn = classify(os.path.join(d, f))
        if ct[2] < 0 or gl[2] < 0:
            print("%-24s 空" % f)
            continue
        # 内容相对容器的越出量（正 = 越出）
        dL = gl[0] - ct[0]
        dT = gl[1] - ct[1]
        dR = ct[2] - gl[2]
        dB = ct[3] - gl[3]
        dmax = max(dL, dT, dR, dB)
        if dmax > 0:
            over += 1
        flag = "**越出 %d**" % dmax if dmax > 0 else "ok"
        print("%-24s %-9s (%3d,%3d)-(%3d,%3d) %3dx%-3d  (%3d,%3d)-(%3d,%3d) %3dx%-3d  %s"
              % (f, "%dx%d" % (w, h), gl[0], gl[1], gl[2], gl[3],
                 gl[2] - gl[0] + 1, gl[3] - gl[1] + 1,
                 ct[0], ct[1], ct[2], ct[3], ct[2] - ct[0] + 1, ct[3] - ct[1] + 1, flag))
        if worst is None or dmax > worst[1]:
            worst = (f, dmax, dL, dT, dR, dB)
    print()
    print("越出容器的帧数 = %d / %d" % (over, len(files)))
    print("最严重 = %s  越出 %d px（左%d 上%d 右%d 下%d；负=未越出）"
          % (worst[0], worst[1], worst[2], worst[3], worst[4], worst[5]))
    return 0


sys.exit(main())
