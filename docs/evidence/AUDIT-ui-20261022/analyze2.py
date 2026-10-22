import os
import numpy as np
from PIL import Image
base = r'C:\Users\19155\Desktop\MacFolder\docs\evidence\AUDIT-ui-20261022'
out = os.path.join(base,'analysis')
os.makedirs(out, exist_ok=True)

def bright_bbox(path):
    im = np.asarray(Image.open(path).convert('RGBA')).astype(np.int32)
    a = im[:,:,3]; rgb = im[:,:,:3]
    # 文字是白色系：亮度高且不透明（面板底为 ~200 灰）
    t = (a>200) & (rgb.min(axis=2)>235)
    ys, xs = np.where(t)
    if len(xs)==0: return None
    return (xs.min(), ys.min(), xs.max(), ys.max(), len(xs)), im

for name in ['空态.png']:
    r, im = bright_bbox(os.path.join(base,'render',name))
    print(name, 'white-text bbox', r, 'img', im.shape)
    if r:
        x0,y0,x1,y1,n = r
        # 逐行白色像素数
        a = im[:,:,3]; rgb=im[:,:,:3]
        t = (a>200) & (rgb.min(axis=2)>235)
        for y in range(max(0,y0-3), min(im.shape[0], y1+4)):
            print('  y=%3d n=%3d xs=%s' % (y, int(t[y].sum()), (int(np.where(t[y])[0].min()), int(np.where(t[y])[0].max())) if t[y].any() else None))
        # 背景层次：面板内平均色
        pan = a>200
        print('  panel mean rgb', rgb[pan].mean(axis=0), 'panel bbox rows', np.where(pan.any(axis=1))[0].min(), np.where(pan.any(axis=1))[0].max())
