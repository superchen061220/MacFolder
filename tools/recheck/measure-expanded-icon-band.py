# MacFolder · 展开态「图标块 / 微预览」是否绘制（只读诊断）
# UI-v4 §2.5 明文：「微预览（展开时）… **保留显示**（保持"文件夹"身份）」
# 实测方法：分带统计 alpha，看展开态画布顶部（图标块所在带）有没有内容。
# 用法：<bundled py> -X utf8 tools/recheck/measure-expanded-icon-band.py
import os
import sys

from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
P = os.path.join(ROOT, "docs", "evidence", "B4-widget-out", "expand-03-展开完成.png")
DPI = 125.0 / 100.0     # 该批截图 @120dpi（=125%）


def main():
    img = Image.open(P).convert("RGBA")
    a = img.getchannel("A")
    W, H = img.size
    icon = int(round(96 * DPI))    # 96 DIP 图标块
    print(f"# {os.path.basename(P)}  {W}x{H}  (DPI 缩放 {DPI})")
    print(f"# 图标块应为 {icon}x{icon}，面板顶应在 y≈{icon}+{int(round(8 * DPI))}")
    print()

    # 逐行最大 alpha（0..icon+20 行）
    print("## 顶部逐行最大 alpha（前 24 行，步长 4）")
    for y in range(0, min(H, icon + 20), 4):
        row = [a.getpixel((x, y)) for x in range(W)]
        print(f"   y={y:<4} max={max(row):<4}")
    print()

    # 图标块整体
    box = (0, 0, icon, icon)
    sub = a.crop(box)
    mx = max(sub.getdata())
    nz = sum(1 for v in sub.getdata() if v > 8)
    print(f"## 图标块区域 {box}")
    print(f"   alpha 最大值 = {mx}    非零(>8)像素 = {nz} / {icon * icon}")
    print("   → " + ("**空**：展开态没有绘制图标块/微预览（与 UI-v4 §2.5「保留显示」不符）"
                     if nz == 0 else "有内容"))
    print()

    # 对照：面板区域
    pbox = (0, icon + 10, W, H)
    psub = a.crop(pbox)
    pnz = sum(1 for v in psub.getdata() if v > 8)
    print(f"## 对照·面板区域 {pbox}")
    print(f"   非零(>8)像素 = {pnz} / {psub.width * psub.height}")
    print("   → " + ("有内容（面板在画）" if pnz > 0 else "也是空？"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
