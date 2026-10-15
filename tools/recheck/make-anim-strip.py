# 把展开动画的定序帧拼成一条横向序列图，便于一眼看清"运动形态"。
#
# 为什么需要：机器断言只能证明"变了 / 尺寸递增 / 两端精确"，证明不了**形态对不对**。
#   KI-110（向一边打开）与 KI-111（两套内容重影）都是"断言全绿但形态不可用"，
#   靠定序帧**目视**才发现 ⇒ 把序列拼成一张图，作为人工复核的固定产出。
#
# 用法：& $py -X utf8 tools/recheck/make-anim-strip.py <帧目录> <输出png> [每帧最多宽]
import sys, os
from PIL import Image, ImageDraw

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.environ.get('TEMP', '.'), 'mf-gate-spread2-test-widget')
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.environ.get('TEMP', '.'), 'anim-strip.png')
    maxw = int(sys.argv[3]) if len(sys.argv) > 3 else 300

    names = ['anim-lp-000.png', 'anim-lp-025.png', 'anim-lp-050.png', 'anim-lp-075.png', 'anim-lp-100.png']
    labels = ['p=0.00 收起', 'p=0.25', 'p=0.50', 'p=0.75', 'p=1.00 展开']
    imgs = []
    for n in names:
        p = os.path.join(src, n)
        if not os.path.exists(p):
            print('MISSING', p); return 2
        im = Image.open(p).convert('RGBA')
        # 等比缩到 maxw 宽以内
        if im.width > maxw:
            h = max(1, int(round(im.height * maxw / im.width)))
            im = im.resize((maxw, h), Image.LANCZOS)
        imgs.append(im)

    # 统一高度：底部对齐（窗口从下往上长，底部对齐更能看出"铺开"）
    H = max(i.height for i in imgs)
    pad = 10
    lab = 22
    W = sum(i.width for i in imgs) + pad * (len(imgs) + 1)
    canvas = Image.new('RGBA', (W, H + lab + pad * 2), (24, 26, 32, 255))
    d = ImageDraw.Draw(canvas)
    x = pad
    for im, lb in zip(imgs, labels):
        y = pad + lab + (H - im.height)
        canvas.alpha_composite(im, (x, y))
        d.text((x + 2, pad + 4), lb, fill=(230, 232, 238, 255))
        x += im.width + pad
    canvas.convert('RGB').save(out)
    print('OK', out, canvas.size)
    return 0

sys.exit(main())
