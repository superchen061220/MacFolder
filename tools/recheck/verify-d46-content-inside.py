# 量「内部（内容）是否始终在外框（窗口/面板）里面」。
#
# 用户上报：「內部和外部的速度可以调整一下，尽量让内部始终在外框里面」
#   ⇒ 怀疑内容在某些帧跑到了外框边缘之外（被裁切）或贴边。
#
# 判据怎么量（关键，别量错对象）：
#   · 渲染面（canvas）**就是窗口矩形** ⇒ 内容一旦越出 canvas 就会被裁掉，
#     所以"越界"表现为**内容贴到 canvas 边缘（留白=0）**，而不是出现画面外的像素。
#   · "内容" = **高饱和像素（图标）** + **白字（标签/名称）**；
#     深色玻璃容器（低饱和、alpha 低）**故意铺满窗口**，不能把它当内容，否则永远"贴边"。
#   · 外框 = canvas 本身。另有"面板容器"的可见轮廓（渐变玻璃+1px 亮边），
#     用 alpha 阈值 >20 仅能圈到它的足迹。
#
# 用法：& $py -X utf8 tools/recheck/verify-d46-content-inside.py <帧目录> <前缀>
#   例：… <dir> collapse-p   /  … <dir> morph-p
import os
import sys

from PIL import Image


def analyse(path):
    im = Image.open(path).convert("RGBA")
    px = im.load()
    w, h = im.size

    def spans(pred):
        l, t, r, b, n = w, h, -1, -1, 0
        for y in range(h):
            for x in range(w):
                if pred(*px[x, y]):
                    n += 1
                    if x < l: l = x
                    if y < t: t = y
                    if x > r: r = x
                    if y > b: b = y
        return (l, t, r, b, n)

    def is_icon(r, g, b, a):
        return a > 60 and (max(r, g, b) - min(r, g, b)) > 60

    def is_white(r, g, b, a):
        return a > 200 and r >= 248 and g >= 248 and b >= 248

    def is_opaque(r, g, b, a):
        return a > 20

    return {
        "size": (w, h),
        "icon": spans(is_icon),
        "white": spans(is_white),
        "opaque": spans(is_opaque),
    }


def main():
    d = sys.argv[1]
    prefix = sys.argv[2] if len(sys.argv) > 2 else "collapse-p"
    files = sorted(f for f in os.listdir(d)
                   if f.startswith(prefix) and f.endswith(".png"))
    if not files:
        print("没有匹配 %s* 的帧" % prefix)
        return 2

    print("=== %s* 共 %d 帧：『外框(画布) vs 内容(图标∪白字) 里侧留白』===" % (prefix, len(files)))
    print("%-22s %-9s %-22s %-24s %s"
          % ("frame", "画布", "图标 bbox", "四边留白(左右上下)", "判定"))
    worst = None
    for f in files:
        a = analyse(os.path.join(d, f))
        w, h = a["size"]
        il, it, ir, ib, in_ = a["icon"]
        wl, wt, wr, wb, wn = a["white"]
        # 内容 = 图标 ∪ 白字
        cands = [c for c in [(il, it, ir, ib), (wl, wt, wr, wb)] if c[2] >= 0]
        if not cands:
            print("%-22s %-9s %-22s %-24s %s" % (f, "%dx%d" % (w, h), "无", "-", "空帧"))
            continue
        cl = min(c[0] for c in cands)
        ct = min(c[1] for c in cands)
        cr = max(c[2] for c in cands)
        cb = max(c[3] for c in cands)
        mL, mT, mR, mB = cl, ct, (w - 1 - cr), (h - 1 - cb)
        m = min(mL, mT, mR, mB)
        verdict = "贴边/越界!" if m <= 1 else ("偏小 %d" % m if m < 3 else "ok")
        print("%-22s %-9s (%3d,%3d)-(%3d,%3d) %2dx%-3d  %3d/%3d/%3d/%3d      %s"
              % (f, "%dx%d" % (w, h), il, it, ir, ib, ir - il + 1, ib - it + 1,
                 mL, mT, mR, mB, verdict))
        if worst is None or m < worst[1]:
            worst = (f, m, mL, mT, mR, mB, w, h)
    print()
    print("最贴边帧 = %s  最小留白=%dpx（左%d 上%d 右%d 下%d，画布 %dx%d）"
          % (worst[0], worst[1], worst[2], worst[3], worst[4], worst[5], worst[6], worst[7]))
    return 0


sys.exit(main())
