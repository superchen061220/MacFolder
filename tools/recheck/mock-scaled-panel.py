import os, sys
from PIL import Image, ImageDraw

d = os.path.join(os.environ['TEMP'], 'mf-gate-spread2-test-widget')
block = Image.open(os.path.join(d, 'anim-lp-000.png')).convert('RGBA')   # 120x85 收起态（原窗口）
panel = Image.open(os.path.join(d, 'anim-lp-100.png')).convert('RGBA')   # 405x550 展开态
print('block', block.size, 'panel', panel.size)

# 候选模型：内容 = 面板按窗口尺寸缩放（单层，无交叉淡变、无重影）
sizes = [(120, 85), (191, 201), (263, 318), (334, 434), (405, 550)]
frames = []
for (w, h) in sizes:
    im = panel.resize((w, h), Image.LANCZOS)
    frames.append(im)

# 拼图：上排 = 真实收起态（原窗口）+ 现有"揭示"模型；下排 = "内容随窗口缩放"
pad = 12
lab = 20
H = max([f.height for f in frames] + [block.height, panel.height])
W = sum(f.width for f in frames) + pad * (len(frames) + 1)
canvas = Image.new('RGBA', (W, H * 2 + lab * 2 + pad * 3), (22, 24, 30, 255))
dr = ImageDraw.Draw(canvas)

# 上排：真实收起态（原窗口，未缩放）
x = pad
y = pad + lab + (H - block.height)
canvas.alpha_composite(block, (x, y))
dr.text((x, pad + 2), 'original window (collapsed, 120x85)', fill=(255, 220, 120, 255))

# 下排：面板按窗口尺寸缩放
x = pad
y = pad * 2 + lab * 2 + H
for im, (w, h) in zip(frames, sizes):
    yy = y + (H - im.height)
    canvas.alpha_composite(im, (x, yy))
    dr.text((x, y - lab + 2), f'{w}x{h}', fill=(190, 200, 215, 255))
    x += im.width + pad
dr.text((pad, y - lab + 2 + 0), '', fill=(0, 0, 0, 0))
dr.text((pad, pad * 2 + lab + H + 2), 'MODEL B: panel scaled to window (content scales with window)',
        fill=(140, 220, 160, 255))

out = os.path.join(os.environ['TEMP'], 'anim-models-compare.png')
canvas.convert('RGB').save(out)
print('OK', out, canvas.size)
