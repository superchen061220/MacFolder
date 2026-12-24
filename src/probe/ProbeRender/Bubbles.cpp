#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"

namespace mf::probe::render {
void Cases::Bubbles(const std::wstring& outDir) {
  // ================= B7b-3b/3c（2026-10-28）：自绘气泡 =================
  //   为什么这一节放在渲染门禁里（而不是 widget）：气泡出图**不需要窗口** ——
  //   `RenderBubble` 只吃工厂、吐 CPU 缓冲。窗口/ULW 那一层属人工验收（真机看一眼）。
  gate.Row(L"\n## B7b-3b/3c 气泡（tooltip / 反馈）");
  {
    BubbleMetrics mShort, mLong, mClip, mHi;
    BubbleInput bShort;
    bShort.text = L"记事本";
    bShort.dpi = 96;
    mShort = renderer.MeasureBubble(bShort);

    BubbleInput bLong = bShort;
    bLong.text = L"Visual Studio Code 安装程序（用户）";
    mLong = renderer.MeasureBubble(bLong);

    BubbleInput bClip = bLong;
    bClip.maxTextWidthPx = 120;
    mClip = renderer.MeasureBubble(bClip);

    BubbleInput bHi = bShort;
    bHi.dpi = 144;
    mHi = renderer.MeasureBubble(bHi);

    // ① 量测自洽：高 = 行高 + 上下内边距（96dpi: 17 + 12 = 29）
    gate.Check(L"气泡：短文本量测成功且高 = 行高+内边距", mShort.ok && mShort.h == 29,
          L"h=" + std::to_wstring(mShort.h) + L" ok=" + std::to_wstring((int)mShort.ok));
    gate.Check(L"气泡：短文本未被判截断", mShort.ok && !mShort.truncated,
          L"truncated=" + std::to_wstring((int)mShort.truncated));
    // ② 宽度单调：更长的文本 ⇒ 更宽（否则说明量的是固定宽，判据会全假）
    gate.Check(L"气泡：文本更长 ⇒ 气泡更宽", mLong.ok && mLong.w > mShort.w + 20,
          L"短=" + std::to_wstring(mShort.w) + L" 长=" + std::to_wstring(mLong.w));
    // ③ 上限：给了 maxTextWidthPx ⇒ 判截断、且宽 = 上限 + 2×内边距（96dpi: 120 + 20 = 140）
    gate.Check(L"气泡：超上限被判截断且宽=上限+内边距", mClip.ok && mClip.truncated && mClip.w == 140,
          L"w=" + std::to_wstring(mClip.w) + L" trunc=" + std::to_wstring((int)mClip.truncated));
    // ④ DPI 缩放：144dpi 的高应为 96dpi 的 1.5 倍（±1px 取整）
    gate.Check(L"气泡：DPI 144 ⇒ 高度按 1.5× 放大", mHi.ok && mHi.h >= 43 && mHi.h <= 45,
          L"h96=" + std::to_wstring(mShort.h) + L" h144=" + std::to_wstring(mHi.h));

    RenderSurface bs;
    BubbleMetrics got;
    const bool drew = renderer.RenderBubble(bShort, &bs, &got);
    gate.Check(L"气泡：出图成功且尺寸 == 量测结果",
          drew && bs.w == mShort.w && bs.h == mShort.h,
          L"drew=" + std::to_wstring((int)drew) + L" w=" + std::to_wstring(bs.w) + L"x" +
              std::to_wstring(bs.h));
    if (drew) {
      // ⑤ 圆角外**真的透明**（左上角 2×2）：ULW 下不透明就会露出一块黑角
      const bool cornerClear = bs.AlphaAt(0, 0) == 0 && bs.AlphaAt(1, 1) == 0 &&
                               bs.AlphaAt(bs.w - 1, 0) == 0;
      gate.Check(L"气泡：圆角外逐像素透明", cornerClear,
            L"a00=" + std::to_wstring(bs.AlphaAt(0, 0)) + L" a11=" + std::to_wstring(bs.AlphaAt(1, 1)));
      // ⑥ 底足够实（中心 alpha ≥ 200）：气泡要在任意壁纸上可读，不许"半透到看不见"
      const int ca = bs.AlphaAt(bs.w / 2, bs.h / 2);
      gate.Check(L"气泡：中心底色足够实（alpha≥200）", ca >= 200, L"alpha=" + std::to_wstring(ca));
      // ⑦ 文本真的画上了：中部行带里"接近白"的像素 ≥ 8（深色档 = 白字）
      int white = 0;
      for (int y = bs.h / 2 - 6; y <= bs.h / 2 + 6; ++y) {
        for (int x = 2; x < bs.w - 2; ++x) {
          const uint8_t* p = bs.Px(x, y);
          if (p[3] > 200 && p[2] > 200 && p[1] > 200 && p[0] > 200) ++white;
        }
      }
      gate.Check(L"气泡：文字像素存在（中部行带白点≥8）", white >= 8, L"white=" + std::to_wstring(white));
      // ⑧ 确定性：同一输入连画两次逐字节相同（否则 ULW 会每次闪一下）
      RenderSurface bs2;
      const bool drew2 = renderer.RenderBubble(bShort, &bs2);
      gate.Check(L"气泡：同输入两次出图逐字节相同",
            drew2 && bs2.w == bs.w && bs2.h == bs.h && bs2.bgra == bs.bgra,
            L"drew2=" + std::to_wstring((int)drew2));
      const std::wstring bp = outDir.empty() ? std::wstring() : outDir + L"\\B7b3c-bubble.png";
      if (!bp.empty()) {
        Renderer::SavePng(bp, bs);
        gate.Row(L"对照图：" + bp);
      }
    }

    // ⑨ 截断判定（3b 的"该不该弹"）：同一个 95px 格子里，短名不截断、超长名截断
    const bool tShort = renderer.NameTruncatedInCell(L"邮件", 95, 95, 96);
    const bool tLong =
        renderer.NameTruncatedInCell(L"Windows PowerShell 命令行工具（管理员）", 95, 95, 96);
    gate.Check(L"名称截断判定：短名不截断", !tShort, L"实测=" + std::to_wstring((int)tShort));
    gate.Check(L"名称截断判定：超长名判为截断", tLong, L"实测=" + std::to_wstring((int)tLong));
  }
}

}  // namespace mf::probe::render
