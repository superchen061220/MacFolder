import sys, os
from PIL import Image
import numpy as np

base = r'C:\Users\19155\Desktop\MacFolder\docs\evidence\AUDIT-ui-20261022'
out = os.path.join(base, 'analysis')
os.makedirs(out, exist_ok=True)

def crop_scale(src, box, scale, dst):
    im = Image.open(src).convert('RGBA')
    c = im.crop(box)
    c = c.resize((c.width*scale, c.height*scale), Image.NEAREST)
    # 棋盘底以便看透明
    bg = Image.new('RGBA', c.size, (255,255,255,255))
    bg.alpha_composite(c)
    bg.convert('RGB').save(dst)
    print('wrote', dst, c.size)

# 1) 收起态 9+ 角标
crop_scale(os.path.join(base,'render','收起态(12项).png'), (40,120,190,190), 4, os.path.join(out,'collapsed-badge-4x.png'))
# 2) 空态两行文案
crop_scale(os.path.join(base,'render','空态.png'), (0,30,152,96), 4, os.path.join(out,'empty-text-4x.png'))
# 3) 192dpi 底部标签
crop_scale(os.path.join(base,'render','3x3@192dpi(200%).png'), (0,360,440,440), 3, os.path.join(out,'192-bottom-3x.png'))
# 4) dump 玻璃四角与边
crop_scale(os.path.join(base,'dump','widget-backdrop.png'), (0,0,80,80), 4, os.path.join(out,'dump-corner-4x.png'))
crop_scale(os.path.join(base,'dump','widget-backdrop.png'), (195,0,275,80), 4, os.path.join(out,'dump-corner-r-4x.png'))

a = np.asarray(Image.open(os.path.join(base,'dump','widget-backdrop.png')).convert('RGBA')).astype(np.int16)
b = np.asarray(Image.open(os.path.join(base,'dump','widget-nobackdrop.png')).convert('RGBA')).astype(np.int16)
print('shapes', a.shape, b.shape)
d = np.abs(a-b)
print('dump backdrop vs nobackdrop: meanRGBdiff=%.3f max=%d changed(>2 sumRGB)=%d/%d' % (
    d[:,:,:3].mean(), d[:,:,:3].max(), int((d[:,:,:3].sum(axis=2)>2).sum()), a.shape[0]*a.shape[1]))

# 5) 3x3@192 面板底部与最后一行文字边界
im = np.asarray(Image.open(os.path.join(base,'render','3x3@192dpi(200%).png')).convert('RGBA'))
h,w,_ = im.shape
alpha = im[:,:,3]
opaque = alpha>8
rows = np.where(opaque.any(axis=1))[0]
print('192 opaque rows', rows.min(), rows.max(), 'height', h)
# 找底部 3 行标签的深色文字：亮度低且 alpha 高
rgb = im[:,:,:3].astype(np.int32)
lum = rgb.mean(axis=2)
text = (alpha>128) & (lum<110)
ys = np.where(text.any(axis=1))[0]
print('192 dark-text rows max', ys.max(), 'panel-bottom', rows.max())
# 每行底部 12 像素内文本像素数
for y in range(rows.max()-16, rows.max()+1):
    print(' y=%d textpx=%d' % (y, int(text[y].sum()) if 0<=y<h else -1))

# 6) 空态文字行边界
im2 = np.asarray(Image.open(os.path.join(base,'render','空态.png')).convert('RGBA'))
alpha2 = im2[:,:,3]; lum2 = im2[:,:,:3].astype(np.int32).mean(axis=2)
t2 = (alpha2>128) & (lum2<120)
rows2 = np.where(t2.any(axis=1))[0]
print('empty text rows', [(int(y), int(t2[y].sum())) for y in range(rows2.min(), rows2.max()+1) if t2[y].sum()>0][-12:])
print('empty panel rows', np.where(alpha2>8)[0].min(), np.where(alpha2>8)[0].max())
