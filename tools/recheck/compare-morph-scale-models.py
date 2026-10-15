# KI-128 对照图：形变期内容缩放模型 三选一（帧来自**产品真实渲染器**，不是模拟）
#
# 用法：& $py -X utf8 tools/recheck/compare-morph-scale-models.py <门禁产物目录> <输出png>
# 读法：同一列 = 同一进度 p。看 ① 图标/文字有没有被拉长压扁；② 容器边缘是否露玻璃（contain）；
#       ③ 内容是否被裁掉（cover）。
import os, sys
from PIL import Image, ImageDraw

PS = [10, 15, 20, 25, 30]
ROWS = [('fill（现状：逐轴铺满，图标被拉伸/压扁）', 'fill'),
        ('contain（方案 A：等比取小 ⇒ 不裁切，容器边缘露玻璃）', 'contain'),
        ('cover（方案 B：等比取大 ⇒ 铺满，超出被裁）', 'cover')]


def main():
    d = sys.argv[1]
    out = sys.argv[2]
    cell = 230
    pad, lab, head = 12, 24, 30
    W = head + len(PS) * (cell + pad) + pad
    H = head + len(ROWS) * (lab + cell + pad) + 26
    canvas = Image.new('RGB', (W, H), (24, 26, 32))
    dr = ImageDraw.Draw(canvas)
    dr.text((pad, 8), 'KI-128 · 形变交集区的内容缩放模型对照（真实渲染帧，垫浅灰底）', fill=(232, 234, 240))
    for c, p in enumerate(PS):
        dr.text((head + c * (cell + pad) + 2, 20), 'p=%d%%' % p, fill=(180, 190, 210))
    y = head
    for title, tag in ROWS:
        dr.text((pad, y + 4), title, fill=(255, 214, 120))
        y += lab
        for c, p in enumerate(PS):
            f = os.path.join(d, 'morphscale-%s-p%03d.png' % (tag, p))
            x = head + c * (cell + pad)
            if not os.path.exists(f):
                dr.text((x + 6, y + 6), '(缺)', fill=(200, 90, 90))
                continue
            im = Image.open(f).convert('RGBA')
            if im.width > cell:
                im = im.resize((cell, max(1, int(im.height * cell / im.width))), Image.LANCZOS)
            base = Image.new('RGBA', (cell, cell), (208, 210, 216, 255))   # 浅灰底：半透明玻璃才看得见
            base.alpha_composite(im, (0, cell - im.height))
            canvas.paste(base.convert('RGB'), (x, y))
            dr.rectangle([x - 1, y - 1, x + cell, y + cell], outline=(70, 76, 92))
        y += cell + pad
    dr.text((pad, H - 20), '注意 contain 的第一列：容器铺满窗口、内容等比内缩 ⇒ 四周会露出玻璃（这是取舍，不是缺陷）。',
            fill=(180, 190, 210))
    canvas.save(out)
    print('OK', out, canvas.size)
    return 0


sys.exit(main())
