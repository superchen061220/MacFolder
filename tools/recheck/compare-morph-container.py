# 形变期容器「修复前 / 修复后」对照图（KI-124 + KI-121）。
#
# 为什么需要：KI-124 是**观感**缺陷（动画开头"玻璃闪一下没了"），机器数字能证明"边缘 alpha=0"，
#   但给人复核的是**画面**。本题出四行：修复前/修复后的**画面**（垫浅色底，否则半透明玻璃看不出）
#   与**alpha 通道**（黑=完全透明）——后者是判据的直读，0 与 72 肉眼立辨。
#
# 用法：& $py -X utf8 tools/recheck/compare-morph-container.py <修复前目录> <修复后目录> <输出png> [放大倍数]
import sys, os
from PIL import Image, ImageDraw

PS = [5, 10, 15, 20, 25, 30, 50]


def load(d, p, scale, mode):
    f = os.path.join(d, 'morph-p%03d.png' % p)
    if not os.path.exists(f):
        return None
    im = Image.open(f).convert('RGBA')
    if mode == 'alpha':
        a = im.split()[3].point(lambda v: v)          # alpha 原值 → 灰度
        im = Image.merge('RGBA', (a, a, a, Image.new('L', im.size, 255)))
    return im.resize((im.width * scale, im.height * scale), Image.NEAREST)


def main():
    before, after, out = sys.argv[1], sys.argv[2], sys.argv[3]
    scale = int(sys.argv[4]) if len(sys.argv) > 4 else 2

    rows = [
        ('修复前 · 画面（垫浅灰底）', before, 'rgb'),
        ('修复后 · 画面（垫浅灰底）', after, 'rgb'),
        ('修复前 · alpha 通道（黑 = 完全透明 ⇒ 那一帧没有容器）', before, 'alpha'),
        ('修复后 · alpha 通道（全程都有容器）', after, 'alpha'),
    ]
    lab_h, pad, head = 26, 12, 30
    maxw = maxh = 0
    for _, d, mode in rows:
        for p in PS:
            im = load(d, p, scale, mode)
            if im:
                maxw = max(maxw, im.width + 2)
                maxh = max(maxh, im.height + 2)
    cell_w = maxw + pad
    W = head + len(PS) * cell_w + pad
    H = head + len(rows) * (lab_h + maxh + pad) + pad
    canvas = Image.new('RGB', (W, H), (24, 26, 32))
    d = ImageDraw.Draw(canvas)
    d.text((pad, 8), '形变期容器：修复前 / 修复后（同一批进度，%dx）' % scale, fill=(230, 232, 238))
    for c, p in enumerate(PS):
        d.text((head + c * cell_w + 2, 8), 'p=%d%%' % p, fill=(180, 190, 210))
    y = head
    for title, folder, mode in rows:
        d.text((pad, y + 6), title, fill=(255, 214, 120))
        y += lab_h
        for c, p in enumerate(PS):
            im = load(folder, p, scale, mode)
            x = head + c * cell_w
            if im:
                if mode == 'rgb':
                    # ⚠ 必须垫**浅色**底再合成：容器是"深色罩 30%→16% + 白 7% + 白描边 34%"的
                    #   半透明玻璃，直接贴在深色画布上**看不出来**（首版就因此两张图看起来一样）。
                    base = Image.new('RGBA', (im.width, im.height), (208, 210, 216, 255))
                    base.alpha_composite(im)
                    canvas.paste(base.convert('RGB'), (x, y))
                else:
                    canvas.paste(im.convert('RGB'), (x, y))
                d.rectangle([x - 1, y - 1, x + im.width, y + im.height], outline=(70, 76, 92))
            else:
                d.text((x + 6, y + 6), '(缺)', fill=(200, 90, 90))
        y += maxh + pad
    canvas.save(out)
    print('OK', out, canvas.size)
    return 0


sys.exit(main())
