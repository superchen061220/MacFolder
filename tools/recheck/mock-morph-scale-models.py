# 形变期缩放模型对照（KI-128 候选）：现状 vs 方案 A（等比 contain）vs 方案 B（等比 cover）
#
# 为什么要这张图（项目已固化的惯例，KI-110/111/114 的教训）：
#   "压缩/抽动"这类问题**必须先把动画中段画出来**再改代码 —— 端点帧都正常，
#   问题只出在两趟复合的交集区（p≈15–30%）。
#
# 做法：用**真实渲染器**产出的两张端点帧（收起态 `anim-lp-000.png`、展开态 `anim-lp-100.png`）
#   按三种模型的缩放/对齐规则合成中间帧，并按产品自己的权重曲线（BlockAlphaFor/PanelAlphaFor）
#   做**预乘加权合成** —— 与 Renderer::BlendSurfaces 同一算法。
#   ⚠ 自证：脚本同样用该模拟器重算"现状"那一行，并与**产品真实渲染的** `morph-pXXX.png` 逐像素比对，
#     打印平均绝对差 —— 模拟器若不像产品，A/B 两行的可信度就不成立（不打印就是空口）。
#
# 用法：& $py -X utf8 tools/recheck/mock-morph-scale-models.py <门禁产物目录> <输出png>
import os, sys
import numpy as np
from PIL import Image, ImageDraw

COLL = (120, 85)      # 收起态包围盒（产品日志实测）
PANEL = (405, 420)    # 展开态面板（产品日志实测）
PS = [0.10, 0.15, 0.20, 0.25, 0.30]     # 交集区采样（权重曲线 0.15–0.30）


def win(p):
    return (COLL[0] + p * (PANEL[0] - COLL[0]), COLL[1] + p * (PANEL[1] - COLL[1]))


def blk_a(p):
    return 1.0 if p <= 0.15 else (0.0 if p >= 0.30 else (0.30 - p) / 0.15)


def pan_a(p):
    return 0.0 if p <= 0.15 else (1.0 if p >= 0.30 else (p - 0.15) / 0.15)


def place(src, W, H, mode):
    """按模型把一张源图放进 W×H 画布（居中；越界裁剪即 cover）。"""
    W, H = int(round(W)), int(round(H))
    sw, sh = src.size
    if mode == 'current':          # 现状：逐轴铺满（非等比）
        fx, fy = W / sw, H / sh
    elif mode == 'contain':        # A：等比，取较小的倍率（内缩，容器边缘露玻璃）
        s = min(W / sw, H / sh); fx = fy = s
    else:                          # B：等比，取较大的倍率（铺满，超出部分裁掉）
        s = max(W / sw, H / sh); fx = fy = s
    nw, nh = max(1, int(round(sw * fx))), max(1, int(round(sh * fy)))
    im = src.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    canvas.paste(im, ((W - nw) // 2, (H - nh) // 2))
    return canvas


def blend(a, b, wa, wb):
    """与 Renderer::BlendSurfaces 同一算法：RGB 与 A 同步加权（预乘语义）。"""
    A = np.asarray(a, np.float32) / 255.0
    B = np.asarray(b, np.float32) / 255.0
    aa, bb = A[..., 3:4], B[..., 3:4]
    oa = aa * wa + bb * wb
    num = A[..., :3] * aa * wa + B[..., :3] * bb * wb
    oc = np.where(oa > 1e-6, num / np.maximum(oa, 1e-6), 0.0)
    out = np.concatenate([oc, oa], axis=2)
    return Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8), 'RGBA')


def main():
    src_dir = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else 'morph-models.png'
    block = Image.open(os.path.join(src_dir, 'anim-lp-000.png')).convert('RGBA')
    panel = Image.open(os.path.join(src_dir, 'anim-lp-100.png')).convert('RGBA')
    print('端点帧：block=%s panel=%s' % (block.size, panel.size))

    models = [('现状（逐轴铺满 · 非等比）', 'current'), ('方案 A（等比 contain）', 'contain'),
              ('方案 B（等比 cover）', 'cover')]

    # ---- ① 自证：模拟器重算"现状"，与产品真实渲染的 morph-pXXX.png 比对 ----
    print()
    print('自证（模拟 vs 产品真实渲染，平均绝对差 / 255）：')
    sim_ok = True
    for p in PS:
        W, H = win(p)
        try:
            real = Image.open(os.path.join(src_dir, 'morph-p%03d.png' % int(round(p * 100)))).convert('RGBA')
        except FileNotFoundError:
            print('  p=%3d%%  缺真实帧，跳过' % int(p * 100)); continue
        sim = blend(place(block, W, H, 'current'), place(panel, W, H, 'current'), blk_a(p), pan_a(p))
        if sim.size != real.size:
            sim = sim.resize(real.size, Image.LANCZOS)
        d = np.abs(np.asarray(sim, np.int16) - np.asarray(real, np.int16)).mean()
        flag = 'OK' if d < 6.0 else '偏高（模拟器与产品有偏差，A/B 行仅供参考）'
        if d >= 6.0: sim_ok = False
        print('  p=%3d%%  差=%.2f  %s' % (int(p * 100), d, flag))
    print('  模拟器可信度：%s' % ('通过（差异在抗锯齿/取整量级）' if sim_ok else '存疑 —— 见上面的差'))

    # ---- ② 出图：行 = 模型，列 = p ----
    pad, lab, cellh = 12, 24, 240
    maxW = int(win(max(PS))[0]) + 4
    Wt = pad + maxW + pad
    Ht = pad + lab + len(models) * (lab + cellh + pad) + 24
    canvas = Image.new('RGB', (Wt, Ht), (24, 26, 32))
    dr = ImageDraw.Draw(canvas)
    dr.text((pad, 6), '形变交集区（p=10/15/20/25/30%）：现状 vs 等比方案（三者同尺度同底）', fill=(232, 234, 240))
    y = pad + lab
    for title, mode in models:
        dr.text((pad, y), title, fill=(255, 214, 120))
        y += lab
        row = Image.new('RGB', (maxW * len(PS) + pad * (len(PS) - 1), cellh), (208, 210, 216))
        x = 0
        for p in PS:
            W, H = win(p)
            f = blend(place(block, W, H, mode), place(panel, W, H, mode), blk_a(p), pan_a(p))
            # 逐格居中贴到格子底（浅灰底 ⇒ 半透明玻璃可见）
            cell = Image.new('RGBA', (int(W), cellh), (0, 0, 0, 0))
            cell.alpha_composite(f, (0, cellh - f.height))
            base = Image.new('RGBA', cell.size, (208, 210, 216, 255))
            base.alpha_composite(cell)
            row.paste(base.convert('RGB'), (x, 0))
            dr.text((pad + x + 3, y - lab + 12), 'p=%d%%' % int(p * 100), fill=(150, 160, 180))
            x += int(W) + pad
        canvas.paste(row, (pad, y))
        dr.rectangle([pad, y, pad + row.width, y + row.height], outline=(70, 76, 92))
        y += cellh + pad
    dr.text((pad, Ht - 20), '读法：看图标/文字有没有被拉长压扁（现状有，A/B 无）；A 容器边缘会露一点玻璃，B 会裁掉内容。',
            fill=(180, 190, 210))
    canvas.save(out)
    print()
    print('OK', out, canvas.size)
    return 0


sys.exit(main())
