# D36 改码前确认件：三种「内容在格内的纵向口径」并排对照（用户：「缩放过程中没有保持内部与外框四周等距」）。
#
# 为什么要出这张图（项目惯例：D29 / D32 都是先出对照件再改产品代码）：
#   本轮要回答的是**一个几何选择**，不是"能不能修"。三种口径都"能跑"，但观感与
#   "四边留白是否相等"不同。先把三者画在一起让用户/复核者一眼判定，再动 src/ui/Renderer.cpp。
#
# 做法（不假装能替代真渲染）：从**真实展开帧**里裁出 9 个条目块（图标 + 名称），
#   按各模型算出的「图标在格内的偏移」重排进同尺寸面板，容器用真帧采到的玻璃色重画圆角矩形。
#   ⇒ 条目本身是真渲染的像素，只有"摆放位置"是按模型算的 —— 这正是要对照的量。
#
# 三种模型：
#   A0 = 现状（iconOffY = 6 DIP，收起态口径沿用）
#   A1 = grid-center（内容块在**格内**居中）
#   A2 = grid-center + M 依据改为内容块（**四边严格相等**；本方案推荐档）
#
# 用法：& $py -X utf8 tools/recheck/mock-d36-inset.py <真实展开帧> <输出png>
import os
import sys

from PIL import Image, ImageDraw

DPI = 120
SCALE = DPI / 96.0          # 1.25
S = 85                      # 格边长 px（D33：kTileStepDip=68 DIP @120dpi）
ICON = 60                   # 图标 px
NAME_LINE = round(14 * SCALE)   # 名称行高 px = 17.5 -> 18
NAME_GAP = round(4 * SCALE)     # 图标底 -> 名称顶 = 5
TOP_PAD = round(6 * SCALE)      # kCollapsedTopPadDip = 6 DIP -> 7.5 -> 8

# 内容块高（图标 + 间隙 + 一行名称）
CONTENT_H = ICON + NAME_GAP + NAME_LINE


def margin_for(content_h):
    """M = max(kPadMinDip, ceil((S - content_h)/2))，px。"""
    need = -(-(S - content_h) // 2)          # ceil 整数除法
    return max(round(8 * SCALE), need)


def crop_tiles(frame):
    """从真实展开帧裁 9 个条目块（图标 + 名称），返回 (图块, 图标相对图块左上角的偏移)。

    现状帧的布局（实测）：面板 281、M=13、S=85、图标顶-格顶=25、图标左-格左=13。
    """
    tiles = []
    m = 13
    for r in range(3):
        for c in range(3):
            cellx = m + c * S
            celly = m + r * S
            ix = cellx + 13          # 实测：图标左缘 - 格左 = 13（== M，居中口径）
            iy = celly + 25          # 实测：图标顶 - 格顶 = 25
            box = (max(0, ix - 2), max(0, iy - 2),
                   min(frame.width, ix + ICON + 2), min(frame.height, iy + CONTENT_H + 6))
            tiles.append((frame.crop(box), ix - box[0], iy - box[1]))
    return tiles


def glass_color(frame):
    px = frame.convert('RGBA').load()
    rs = gs = bs = as_ = n = 0
    for y in range(8, 14):
        for x in range(8, 14):
            r, g, b, a = px[x, y]
            rs += r; gs += g; bs += b; as_ += a; n += 1
    return (rs // n, gs // n, bs // n, as_ // n)


def draw_model(tiles, offx, offy, m, title):
    W = H = 2 * m + 3 * S
    im = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([0, 0, W - 1, H - 1], radius=37, fill=GLASS,
                        outline=(255, 255, 255, 87), width=1)
    # 格线（黄）：让人直接看出"格与内容"的关系
    for i in range(4):
        x = m + i * S
        d.line([(x, 0), (x, H)], fill=(255, 214, 120, 90), width=1)
        y = m + i * S
        d.line([(0, y), (W, y)], fill=(255, 214, 120, 90), width=1)
    for idx, (tile, tx, ty) in enumerate(tiles):
        r, c = divmod(idx, 3)
        cellx = m + c * S
        celly = m + r * S
        px_ = cellx + offx - tx
        py_ = celly + offy - ty
        im.alpha_composite(tile, (int(px_), int(py_)))

    # 标注四边留白（内容包络 = 首行图标顶 / 末行文字底；首列图标左 / 末列图标右）
    cT = m + offy
    cB = m + 2 * S + offy + CONTENT_H - 1
    cL = m + offx
    cR = m + 2 * S + offx + ICON - 1
    L, R = cL, W - 1 - cR
    T, B = cT, H - 1 - cB
    band = Image.new('RGBA', (W, 26), (0, 0, 0, 210))
    im.alpha_composite(band, (0, 0))
    d = ImageDraw.Draw(im)
    d.text((6, 3), title, fill=(255, 255, 255, 255))
    d.text((6, 14), "L=%d R=%d T=%d B=%d  dLR=%+d dTB=%+d" %
           (L, R, T, B, L - R, T - B),
           fill=(120, 255, 160, 255) if abs(L - R) <= 1 and abs(T - B) <= 1
           else (255, 140, 140, 255))
    return im, (L, R, T, B)


def main():
    if len(sys.argv) < 3:
        print("用法: mock-d36-inset.py <真实展开帧> <输出png>")
        return 2
    global GLASS
    frame = Image.open(sys.argv[1]).convert('RGBA')
    out = sys.argv[2]
    GLASS = glass_color(frame)
    tiles = crop_tiles(frame)

    m0 = margin_for(ICON)              # A0/A1：M 由**图形**推（现行公式，=13）
    m2 = margin_for(CONTENT_H)         # A2：M 由**内容块**推
    models = [
        ("A0 现状  iconOffY=6DIP(收起态口径)", TOP_PAD, m0),
        ("A1 格内居中 (iconOffY=(S-content)/2)", (S - CONTENT_H) // 2, m0),
        ("A2 格内居中 + M依据=内容块 (推荐)", (S - CONTENT_H) // 2, m2),
    ]
    imgs = []
    rows = []
    for title, offy, m in models:
        im, r = draw_model(tiles, 13, offy, m, title)
        imgs.append(im)
        rows.append((title, r))

    pad = 16
    Wt = sum(i.width for i in imgs) + pad * (len(imgs) + 1)
    Ht = max(i.height for i in imgs) + pad * 2
    canvas = Image.new('RGBA', (Wt, Ht), (32, 34, 40, 255))
    x = pad
    for i in imgs:
        canvas.alpha_composite(i, (x, pad))
        x += i.width + pad
    canvas.save(out)
    print("已写出:", out)
    print()
    print("参数：S=%d ICON=%d CONTENT_H=%d(=图标%d+间隙%d+名称%d)" %
          (S, ICON, CONTENT_H, ICON, NAME_GAP, NAME_LINE))
    print("M(由图形推)=%d   M(由内容块推)=%d" % (m0, m2))
    print()
    for title, r in rows:
        L, R, T, B = r
        ok = "等距" if abs(L - R) <= 1 and abs(T - B) <= 1 else "不等距"
        print("  %-42s L=%3d R=%3d T=%3d B=%3d  dLR=%+d dTB=%+d  [%s]"
              % (title, L, R, T, B, L - R, T - B, ok))
    return 0


sys.exit(main())
