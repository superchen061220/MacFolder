#include "probe/ProbeWidgetDrag.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "common/Dpi.h"
#include "common/Util.h"
#include <windowsx.h>

namespace mf::probe {
void RunDragRegression(FolderWindow& widget, Gate& gate) {
  // ================= 补充审计 X-01~X-03（2026-12-21）：窗口交互回归 =================
  //   X-01：真实鼠标消息拖动的位移基准必须是锚点（产品开 10 DIP 外投影时，窗口左上角
  //         与锚点差 (-13,-10)@120dpi；旧代码拿窗口左上角当基准，一拖就跳）。
  //   X-02：WM_DPICHANGED 只能走 ApplyDpiForWindow；系统 suggested 外框不得写进锚点。
  //   X-03：WM_CANCELMODE 取消图标拖动后必须释放捕获（旧代码只清 drag_，捕获残留）。
  gate.Row(L"\n## 补充审计回归：拖动基准 / DPI 锚点 / WM_CANCELMODE 捕获");
  {
    const HWND wh = widget.hwnd();
    auto lpFor = [](POINT sc, HWND hw) -> LPARAM {
      POINT c = sc;
      ScreenToClient(hw, &c);
      return (LPARAM)(((unsigned short)(unsigned short)c.y << 16) | (unsigned short)c.x);
    };
    auto settleCollapsed = [&widget]() {
      widget.SetExpanded(false);
      while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
    };

    // ---- X-01 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);   // 与 CreateWidget 的产品口径一致
      widget.RelayoutAndRedraw();
      // 先挪到工作区中部：贴着右缘时 +30px 会被 ClampAnchorToWorkArea 正确夹住，
      // 测到的增量就变成"剩余可移动距离"而不是位移基准本身（首次运行实测被夹成 +20）。
      const RECT wk1 = mf::WorkAreaForPoint(POINT{0, 0});
      widget.MoveTo(wk1.left + 300, wk1.top + 250);
      widget.RelayoutAndRedraw();
      const POINT a0 = widget.anchorForTest();
      const RECT w0 = widget.rect();
      const RECT blk = widget.layout().icon;
      const POINT click{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};
      POINT cl{click.x, click.y};
      ScreenToClient(wh, &cl);
      const int moveDx = 30;
      SendMessageW(wh, WM_LBUTTONDOWN, MK_LBUTTON, lpFor(click, wh));
      const bool capOk = widget.captureHeldForTest() && GetCapture() == wh;
      const LPARAM moveLp = (LPARAM)(((unsigned short)(unsigned short)cl.y << 16) |
                                     (unsigned short)(cl.x + moveDx));
      SendMessageW(wh, WM_MOUSEMOVE, MK_LBUTTON, moveLp);
      const POINT a1 = widget.anchorForTest();
      gate.Check(L"X-01 前置：收起态真实鼠标按下取得捕获", capOk,
            L"captureHeld=" + std::to_wstring(widget.captureHeldForTest() ? 1 : 0));
      gate.Check(L"X-01 真实鼠标拖动位移基准 = 锚点（投影边距不引入跳动）",
            a1.x - a0.x == moveDx && a1.y - a0.y == 0,
            L"锚点 (" + std::to_wstring(a0.x) + L"," + std::to_wstring(a0.y) + L") → (" +
                std::to_wstring(a1.x) + L"," + std::to_wstring(a1.y) + L") 增量=(" +
                std::to_wstring(a1.x - a0.x) + L"," + std::to_wstring(a1.y - a0.y) +
                L") 期望=(" + std::to_wstring(moveDx) + L",0) 窗口=" + RectStr(w0));
      SendMessageW(wh, WM_LBUTTONUP, 0, moveLp);
      if (GetCapture() == wh) ReleaseCapture();
      widget.MoveTo(a0.x, a0.y);
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }

    // ---- X-02 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);
      widget.RelayoutAndRedraw();
      const POINT a0 = widget.anchorForTest();
      const RECT w0 = widget.rect();
      RECT suggested{w0.left - 137, w0.top - 91, w0.left - 137 + (w0.right - w0.left),
                     w0.top - 91 + (w0.bottom - w0.top)};
      const UINT curDpi = mf::DpiForWindow(wh);
      SendMessageW(wh, WM_DPICHANGED, MAKEWPARAM(curDpi, curDpi), (LPARAM)&suggested);
      const POINT a1 = widget.anchorForTest();
      const RECT w1 = widget.rect();
      gate.Check(L"X-02 WM_DPICHANGED 不把系统 suggested 外框当作锚点",
            a1.x == a0.x && a1.y == a0.y,
            L"锚点 (" + std::to_wstring(a0.x) + L"," + std::to_wstring(a0.y) + L") → (" +
                std::to_wstring(a1.x) + L"," + std::to_wstring(a1.y) + L") suggested=(" +
                std::to_wstring(suggested.left) + L"," + std::to_wstring(suggested.top) +
                L") 窗口 " + RectStr(w0) + L" → " + RectStr(w1));
      widget.MoveTo(a0.x, a0.y);
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }

    // ---- X-03 ----
    {
      settleCollapsed();
      widget.SetShadowMarginDip(10);
      widget.RelayoutAndRedraw();
      const RECT blk = widget.layout().icon;
      const POINT click{(blk.left + blk.right) / 2, (blk.top + blk.bottom) / 2};
      SendMessageW(wh, WM_LBUTTONDOWN, MK_LBUTTON, lpFor(click, wh));
      const bool held = (GetCapture() == wh) && widget.captureHeldForTest();
      const std::wstring heldDetail =
          L"captureHeld=" + std::to_wstring(held ? 1 : 0);
      SendMessageW(wh, WM_CANCELMODE, 0, 0);
      const bool released = (GetCapture() != wh) && !widget.captureHeldForTest();
      gate.Check(L"X-03 前置：WM_CANCELMODE 前图标拖动持有捕获", held, heldDetail);
      gate.Check(L"X-03 WM_CANCELMODE 取消拖动后释放捕获（captureHeld 归零）",
            released && !widget.dragging(),
            L"GetCapture==hwnd? " + std::to_wstring(GetCapture() == wh ? 1 : 0) +
                L" captureHeld=" + std::to_wstring(widget.captureHeldForTest() ? 1 : 0));
      if (GetCapture() == wh) ReleaseCapture();
      widget.SetShadowMarginDip(0);
      settleCollapsed();
    }
  }
}
}  // namespace mf::probe
