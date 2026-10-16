# D43 改码前确认件：形变路径**终点**与静止收起态的差异（用户：
#   「过渡动画不完整，收缩时会到一个大小后立刻变成一格大小，中间无过程」）。
#
# 实测（收起逐帧，真实动画 dump）：
#   p056  96x96  9 图标铺在面板上
#   p057  95x95  9 图标 + **整块玻璃**（不透明 8907）
#   p058  95x95  块 + 标签（不透明 3969）   ← 与静止收起态**逐字节相同**（差异 0/9025）
#   ⇒ 静止路径正确；**形变路径的终点不等于静止态** ⇒ 末帧硬切。
#
# 差异精确量（p057 vs 收起态）：
#   不透明像素 8907 vs 3969（**多 4938，2.24 倍**）—— 多画了"铺满窗口的玻璃"
#   白字像素      2 vs 125            —— 没画"标签"
#
# 本件把这两个终点帧并排 + 差异图，让"终点不连续"肉眼可见再动代码。
#
# 用法：& $py -X utf8 tools/recheck/mock-d43-endpoint.py <帧目录> <输出png>
import os
import sys

from PIL import Image, ImageChops, ImageDraw

CELL = 190
PAD = 14


def stats(im):
    px = im.convert("RGBA").load()
    w, h = im.size
    ico = wht = op = 0
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a > 20:
                op += 1
            if a > 60 and (max(r, g, b) - min(r, g, b)) > 60:
                ico += 1
            if a > 200 and r >= 248 and g >= 248 and b >= 248:
                wht += 1
    return ico, wht, op


def main():
    if len(sys.argv) < 3:
        print("用法: mock-d43-endpoint.py <帧目录> <输出png>")
        return 2
    d, out = sys.argv[1], sys.argv[2]
    names = [
        ("collapse-p056.png", "p056 末段前一帧"),
        ("collapse-p057.png", "p057 形变路径终点"),
        ("collapse-p058.png", "p058 静止态（首帧）"),
        ("expand-01-收起态.png", "静止收起态（基准）"),
    ]
    imgs = [(n, t, Image.open(os.path.join(d, n)).convert("RGBA")) for n, t in names
            if os.path.exists(os.path.join(d, n))]
    if len(imgs) < 3:
        print("帧不足，需要 collapse-p056/057/058 与 expand-01-收起态.png")
        return 2

    W = CELL * len(imgs) + PAD * (len(imgs) + 1)
    H = CELL + 120
    canvas = Image.new("RGB", (W, H), (26, 28, 34))
    dr = ImageDraw.Draw(canvas)
    dr.text((PAD, 8), "D43 形变终点 vs 静止收起态（并排 + 差异）", fill=(215, 228, 255))

    for i, (name, title, im) in enumerate(imgs):
        x = PAD + i * (CELL + PAD)
        y = 30
        sc = min((CELL - 20) / im.width, (CELL - 20) / im.height, 1.0)
        sh = im.resize((max(1, int(im.width * sc)), max(1, int(im.height * sc))), Image.NEAREST)
        canvas.paste(sh.convert("RGB"), (x + 10, y + 18))
        dr.text((x, y), title, fill=(200, 215, 240))
        ico, wht, op = stats(im)
        dr.text((x, y + CELL - 6), "有色=%d 白字=%d" % (ico, wht), fill=(160, 200, 160))
        dr.text((x, y + CELL + 8), "不透明=%d" % op, fill=(230, 190, 120))

    # 差异图：p057 vs 收起态
    a = dict((t, im) for _, t, im in imgs)
    k1 = "p057 形变路径终点"
    k2 = "静止收起态（基准）"
    if k1 in a and k2 in a:
        y = 30 + CELL + 40
        dr.text((PAD, y - 14), "放大差异：p057 − 收起态（非黑 = 不同）", fill=(255, 180, 180))
        diff = ImageChops.difference(a[k1], a[k2]).convert("RGB")
        sc = min(300 / diff.width, 90 / diff.height, 1.0)
        dh = diff.resize((max(1, int(diff.width * sc)), max(1, int(diff.height * sc))), Image.NEAREST)
        canvas.paste(dh, (PAD, y))
        dr.text((PAD + dh.width + 12, y),
                "多画的 = 铺满窗口的玻璃\n少画的 = 标签",
                fill=(255, 200, 200))

    canvas.save(out)
    print("已写出:", out)
    print()
    for name, title, im in imgs:
        ico, wht, op = stats(im)
        print("  %-26s 有色=%-5d 白字=%-5d 不透明=%-6d" % (title, ico, wht, op))
    return 0


sys.exit(main())
