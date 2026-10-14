# MacFolder · 展开动画三帧像素量测（只读诊断，不进产品）
# 目的：用像素证据回答"展开过渡到底动了什么"：
#   ① 动画中那一帧的窗口尺寸是否已经等于终态（=窗口瞬跳、内容缩放）
#   ② 面板包围盒在 progress=0.5 时是否 ≈ 0.96 倍且**绕面板中心**缩放
#   ③ 展开态下"图标块"区域是否还有内容（UI 规格 §2.5 说微预览要保留显示）
# 用法（bundled python，必须 -X utf8 否则中文乱码）：
#   <py> -X utf8 tools/recheck/measure-expand-frames.py
import os
import sys

from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
D = os.path.join(ROOT, "docs", "evidence", "B4-widget-out")
FRAMES = [
    ("01-collapsed", "expand-01-收起态.png"),
    ("02-mid", "expand-02-动画中(progress=0.5).png"),
    ("03-final", "expand-03-展开完成.png"),
]
ALPHA_MIN = 8   # 视为"有内容"的 alpha 阈值（抗锯齿/淡出入的噪声以下）


def bbox_of(img, alpha_min=ALPHA_MIN, region=None):
    """返回 alpha > alpha_min 的像素包围盒（region 为可选的 (l,t,r,b) 裁剪）。"""
    a = img.getchannel("A")
    if region:
        a = a.crop(region)
        ox, oy = region[0], region[1]
    else:
        ox, oy = 0, 0
    bb = a.point(lambda v: 255 if v > alpha_min else 0).getbbox()
    if bb is None:
        return None
    return (bb[0] + ox, bb[1] + oy, bb[2] + ox, bb[3] + oy)


def alpha_stats(img):
    a = img.getchannel("A")
    hist = a.histogram()
    total = img.width * img.height
    nonzero = sum(hist[ALPHA_MIN + 1:])
    opaque = sum(hist[250:])
    return nonzero, opaque, total


def main():
    print("# 展开动画三帧量测（只读）")
    print(f"# alpha 阈值 = {ALPHA_MIN}（> 视为有内容）")
    data = {}
    for tag, name in FRAMES:
        p = os.path.join(D, name)
        if not os.path.exists(p):
            print(f"FAIL 缺文件: {p}")
            return 2
        img = Image.open(p).convert("RGBA")
        nz, op, total = alpha_stats(img)
        data[tag] = {
            "img": img,
            "size": img.size,
            "bbox": bbox_of(img),
            "nz": nz,
            "op": op,
            "total": total,
        }
        print()
        print(f"## {tag}  {name}")
        print(f"   画布尺寸        = {img.width}x{img.height}")
        print(f"   有内容包围盒    = {data[tag]['bbox']}")
        print(f"   有内容像素      = {nz} / {total}  ({nz * 100.0 / total:.1f}%)")
        print(f"   接近不透明像素  = {op}  ({op * 100.0 / total:.1f}%)")

    # ---- ① 窗口尺寸：动画中是否已经等于终态 ----
    print()
    print("## ① 画布尺寸：动画中 vs 展开完成")
    s2, s3 = data["02-mid"]["size"], data["03-final"]["size"]
    print(f"   动画中={s2}  展开完成={s3}  → " +
          ("相同 ⇒ 窗口在动画开始时就已跳到终态尺寸（动画只缩放内容）" if s2 == s3
           else "不同 ⇒ 窗口尺寸本身在动画中变化"))

    # ---- ② 面板包围盒：缩放倍数与缩放中心 ----
    print()
    print("## ② 面板包围盒（动画中 vs 完成）")
    bb2, bb3 = data["02-mid"]["bbox"], data["03-final"]["bbox"]
    print(f"   动画中 bbox={bb2}")
    print(f"   完成   bbox={bb3}")
    if bb2 and bb3:
        w2, h2 = bb2[2] - bb2[0], bb2[3] - bb2[1]
        w3, h3 = bb3[2] - bb3[0], bb3[3] - bb3[1]
        print(f"   宽 ×{w2 / w3:.4f}   高 ×{h2 / h3:.4f}   (期望 0.92+0.08*0.5=0.96)")
        cx2, cy2 = (bb2[0] + bb2[2]) / 2.0, (bb2[1] + bb2[3]) / 2.0
        cx3, cy3 = (bb3[0] + bb3[3 - 1] + bb3[1]) if False else ((bb3[0] + bb3[2]) / 2.0,
                                                                 (bb3[1] + bb3[3]) / 2.0)
        print(f"   中心 动画中=({cx2:.1f},{cy2:.1f})  完成=({cx3:.1f},{cy3:.1f})  "
              f"位移=({cx2 - cx3:+.1f},{cy2 - cy3:+.1f})")
        print("   → 中心几乎不动 = 绕面板中心缩放（而非绕图标锚点生长）"
              if abs(cx2 - cx3) < 8 and abs(cy2 - cy3) < 8 else
              "   → 中心明显位移 = 锚点/生长方向参与")

    # ---- ③ 展开态下图标块区域是否仍有内容（UI-v4 §2.5「微预览保留显示」）----
    print()
    print("## ③ 展开态「图标块」区域内容（120x120 @125%，左上角）")
    for tag in ("02-mid", "03-final"):
        img = data[tag]["img"]
        icon_region = (0, 0, min(120, img.width), min(120, img.height))
        ib = bbox_of(img, region=icon_region)
        print(f"   {tag}: 图标区有内容包围盒 = {ib}" +
              ("  ⇒ 空（微预览未绘制）" if ib is None else "  ⇒ 有内容"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
