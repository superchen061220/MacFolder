# 对比两种"放大过渡"，供用户拍板（改产品代码之前先出图 —— 已固化的惯例）
#   A 现状：面板在图标右侧 → 窗口朝右长大（"像某一侧展开"）
#   B 手机式：面板**以图标为中心**、尺寸从图标长到面板（纯对称放大，无位移）
# 说明：面板尺寸取真机 405x420（324x336 DIP @120dpi）；收起态取 120x85（块∪标签）。
#   B 用"图标在屏幕中间"展示**干净形态**；另给"图标在左上角（用户当前位置）"看 clamp 影响。
import os
from PIL import Image, ImageDraw

T = os.environ['TEMP']
def load(d, n):
    return Image.open(os.path.join(T, d, n)).convert('RGBA')

block = load('mf-gate-singlecontainer-test-widget', 'anim-lp-000.png')      # 120x85
widgetR = load('mf-gate-singlecontainer-test-widget', 'anim-lp-100.png')    # 535x420 (右向 widget 包围盒)
# 右向时 panel 在 widget 内的 (130,0)-(535,420)
panel = widgetR.crop((130, 0, 535, 420))
print('block', block.size, 'panel', panel.size)

SCR_W, SCR_H = 1920, 1200
STEPS = [0.0, 0.25, 0.5, 0.75, 1.0]

def lerp(a, b, t):
    return a + (b - a) * t

def frame_centered(cx, cy, p):
    """面板以 (cx,cy) 为中心，尺寸从 120x85 长到 405x420。"""
    w = int(round(lerp(120, 405, p)))
    h = int(round(lerp(85, 420, p)))
    win = panel.resize((max(1, w), max(1, h)), Image.LANCZOS) if p > 0 else block
    canvas = Image.new('RGBA', (SCR_W, SCR_H), (30, 34, 44, 255))
    x = int(round(cx - w / 2)); y = int(round(cy - h / 2))
    canvas.alpha_composite(win, (x, y))
    return canvas

def frame_current(p, idx):
    return load('mf-gate-singlecontainer-test-widget', ['anim-lp-000.png','anim-lp-025.png','anim-lp-050.png','anim-lp-075.png','anim-lp-100.png'][idx])

def strip(frames, scale_h):
    """把 5 帧按比例缩小后横排。"""
    sc = scale_h / SCR_H
    small = [f.resize((int(SCR_W * sc), scale_h), Image.LANCZOS) for f in frames]
    pad = 8
    W = sum(s.width for s in small) + pad * (len(small) + 1)
    out = Image.new('RGBA', (W, scale_h + pad * 2), (16, 18, 24, 255))
    x = pad
    for s in small:
        out.alpha_composite(s, (x, pad)); x += s.width + pad
    return out

H = 190
# ⚠ 首版把整块 1920x1200 屏缩到 190px 高 ⇒ 面板只有几十像素，**看不清**（图不可用）。
#   改为**裁到图标附近**再缩放：放大过程才看得见。
CROP_W, CROP_H = 760, 560
def crop_around(img, cx, cy):
    x = max(0, min(SCR_W - CROP_W, int(cx - CROP_W / 2)))
    y = max(0, min(SCR_H - CROP_H, int(cy - CROP_H / 2)))
    return img.crop((x, y, x + CROP_W, y + CROP_H))

rows = []
# A 现状（右向）：直接裁到挂件附近
cur = [frame_current(p, i) for i, p in enumerate(STEPS)]
rows.append(('A  CURRENT: panel sits to the RIGHT of the icon -> grows toward one side',
             strip([crop_around(f, 260, 210) for f in cur], H)))
# B 手机式居中（图标在屏幕中间）
mid = [frame_centered(SCR_W/2, SCR_H/2, p) for p in STEPS]
rows.append(('B  PHONE-STYLE: panel CENTERED on the icon -> symmetric zoom (icon mid-screen)',
             strip([crop_around(f, SCR_W/2, SCR_H/2) for f in mid], H)))
# B' 手机式居中（图标在左上角 = 用户当前位置）
cor = [frame_centered(60, 42, p) for p in STEPS]
rows.append(("B' SAME, but icon at screen top-left (your current spot) -> clamped against edges",
             strip([crop_around(f, 260, 210) for f in cor], H)))

W = max(r[1].width for r in rows)
LAB = 20
tot_h = sum(r[1].height + LAB for r in rows) + 8 * len(rows)
out = Image.new('RGBA', (W, tot_h), (16, 18, 24, 255))
d = ImageDraw.Draw(out)
y = 0
for label, im in rows:
    d.text((8, y + 4), label, fill=(235, 238, 244, 255))
    y += LAB
    out.alpha_composite(im, (0, y))
    y += im.height + 8
p = r'docs\evidence\ANIM-zoom-models-compare-20261015.png'
out.convert('RGB').save(p)
print('OK', p, out.size)
