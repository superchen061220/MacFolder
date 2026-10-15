import os, sys
from PIL import Image

d = os.path.join(os.environ['TEMP'], 'mf-gate-right3-test-widget')
f = os.path.join(d, 'anim-lp-025.png')
im = Image.open(f).convert('RGB')
print('frame', im.size)
# 取左上角第一个图标区域放大 6 倍，看降采样质量
crop = im.crop((0, 0, 90, 70)).resize((90 * 6, 70 * 6), Image.NEAREST)
out = os.path.join(os.environ['TEMP'], 'morph-icon-zoom-025.png')
crop.save(out)
print('OK', out, crop.size)
