# 面板内部格距「对齐桌面格」的对照 mock（方案 A 的改码前确认件）
#
# 背景（实测）：桌面格步 **95×128 px**（LVM_GETITEMSPACING，B4i 已接线）；面板内部格距
#   92 DIP + 8 gap = 100 DIP = **125 px** ⇒ 横向每格宽 32%（125 vs 95）。图标两边都是 60px。
# 方案 A：把面板格距改成**运行时查询到的桌面格步**、图标在格内用桌面同款偏移
#   （左 (95−60)/2 = 17、上 7 —— D24 实测值），面板尺寸由 3×格步 + 边距推出。
#
# 做法（不假装能替代真渲染）：从**真实展开帧**里裁出 9 个条目块，按新格距重排进新面板，
#   容器用真帧里采到的玻璃颜色重画圆角矩形；再叠上桌面格线，让"9 格对应"一眼可见。
#
# 用法：& $py -X utf8 tools/recheck/mock-desktop-grid-panel.py <真实展开帧405x420> <输出png> [格宽px] [格高px]
import os, sys
from PIL import Image, ImageDraw

M = 20          # 面板边距（px，= 16 DIP @120dpi）
ICON = 60       # 图标边长（px）
OLD_PITCH = 125  # 现状：kTileDip 92 + gap 8 = 100 DIP = 125 px
OLD_CELL = 115   # 现状格宽


def crop_tiles(panel):
    """从真实展开帧里裁 9 个条目块（图标 + 名称），并返回它们相对图标左上角的偏移。"""
    tiles = []
    # 现状布局：cellX = M + col*OLD_PITCH，图标在 cellX + (115-60)/2 = +27.5，图标顶 = cellY + 7.5
    for r in range(3):
        for c in range(3):
            cx = M + c * OLD_PITCH
            cy = M + r * OLD_PITCH
            ix = int(cx + (OLD_CELL - ICON) / 2)
            iy = int(cy + 7.5)
            # 连名称一起裁：图标下方再留 40px
            box = (ix - 2, iy - 2, ix + ICON + 2, iy + ICON + 40)
            tiles.append((panel.crop(box), ix - box[0], iy - box[1]))
    return tiles


def glass_color(panel):
    """采一小块"只有玻璃"的区域做容器底色（取左上角内侧 6x6 的均值）。"""
    px = panel.convert('RGBA').load()
    rs = gs = bs = as_ = 0
    n = 0
    for y in range(8, 14):
        for x in range(8, 14):
            r, g, b, a = px[x, y]
            rs += r; gs += g; bs += b; as_ += a; n += 1
    return (rs // n, gs // n, bs // n, as_ // n)


def draw_panel(tiles, W, H, pitchx, pitchy, gcol, grid=None, title=''):
    im = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([0, 0, W - 1, H - 1], radius=37, fill=gcol,
                        outline=(255, 255, 255, 87), width=1)
    if grid:   # 叠桌面格线：从面板边距处起算，每 pitchx/pitchy 一条
        for i in range(grid[0] + 1):
            x = M + i * pitchx
            d.line([(x, 0), (x, H)], fill=(255, 214, 120, 150), width=1)
        for j in range(grid[1] + 1):
            y = M + j * pitchy
            d.line([(0, y), (W, y)], fill=(255, 214, 120, 150), width=1)
    for idx, (t, ox, oy) in enumerate(tiles):
        r, c = idx // 3, idx % 3
        # 图标左上角落在"桌面格内的图标位"：左 (pitchx-ICON)/2、上 7
        ix = M + c * pitchx + (pitchx - ICON) // 2
        iy = M + r * pitchy + 7
        im.alpha_composite(t, (ix - ox, iy - oy))
    return im


def main():
    src, out = sys.argv[1], sys.argv[2]
    cw = int(sys.argv[3]) if len(sys.argv) > 3 else 95
    ch = int(sys.argv[4]) if len(sys.argv) > 4 else 128
    panel = Image.open(src).convert('RGBA')
    tiles = crop_tiles(panel)
    gcol = glass_color(panel)

    # 现状：405x420（3*125 + 2*20 = 415 ≈ 实测 405，取实测尺寸）
    cur = panel.copy()
    # 方案 A：3*格步 + 2*边距
    W2, H2 = 3 * cw + 2 * M, 3 * ch + 2 * M
    new = draw_panel(tiles, W2, H2, cw, ch, gcol)

    # 出图：两列并排，各自叠格线；底下垫浅灰（半透明玻璃才看得见）
    pad, lab, head = 16, 26, 34
    Hc = max(cur.height, new.height)
    Wt = pad + cur.width + pad + new.width + pad
    Ht = head + lab + Hc + pad + 26
    canvas = Image.new('RGB', (Wt, Ht), (24, 26, 32))
    dr = ImageDraw.Draw(canvas)
    dr.text((pad, 8), '面板内部格距：现状（125px 格距） vs 方案 A（= 桌面格步 %dx%d，图标 60px）' % (cw, ch),
            fill=(232, 234, 240))
    for i, (img, t) in enumerate([(cur, '现状：3 列跨 %dpx（格距 125 = 92 DIP + 8 gap）' % cur.width),
                                  (new, '方案 A：3 列跨 %dpx = 3×%d + 2×%d' % (W2, cw, M))]):
        x = pad + (0 if i == 0 else cur.width + pad)
        dr.text((x, head), t, fill=(255, 214, 120) if i == 0 else (140, 220, 160))
        base = Image.new('RGBA', img.size, (208, 210, 216, 255))
        base.alpha_composite(img)
        canvas.paste(base.convert('RGB'), (x, head + lab))
        dr.rectangle([x - 1, head + lab - 1, x + img.width, head + lab + img.height],
                     outline=(70, 76, 92))
    dr.text((pad, Ht - 20), '黄线 = 真实桌面格步（从面板边距起算）：A 的每列/每行都落在一条格线上，9 个条目各占 1 格。',
            fill=(180, 190, 210))
    canvas.save(out)
    print('OK', out, canvas.size, ' 现状=%dx%d A=%dx%d' % (cur.width, cur.height, W2, H2))
    return 0


sys.exit(main())
