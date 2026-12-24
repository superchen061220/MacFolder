#include "probe/ProbeWidget/Cases.h"
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include <cmath>

namespace mf::probe {
void WidgetCases::Snapshots() {
  // ================= ⑦ 定序截图（B4 切片 4：收起 / 动画中 / 展开完成） =================
  gate.Row(L"\n## 定序截图");
  {
    // ⚠ 先把状态复位到"3×3 + 9 项"：上面的翻页测试把网格改成了 5×4/21 项，
    //   不恢复的话三张截图尺寸就不一致，"体积递增"这个判据会被污染。
    widget.SetGrid(mf::GridSpec{3, 3});
    {
      std::vector<mf::FolderWindow::Item> nine;
      for (int i = 0; i < 9; ++i) {
        mf::FolderWindow::Item it;
        it.name = L"条目 " + std::to_wstring(i);
        it.entryPath = L"C:\\Windows\\System32\\notepad.exe";
        nine.push_back(it);
      }
      widget.SetItems(std::move(nine));
    }
    widget.RelayoutAndRedraw();
    // 走**产品自己的渲染路径**（FolderWindow::RenderToSurface），不是另画一份 ——
    //   这样截图与用户看到的是同一条代码路径；且**不抓屏**（红线①无冲突）。
    // "动画中"那一帧用 progress=0.5 渲染，**与真实时序无关**，每次跑逐字节可复现。
    struct Shot { const wchar_t* name; double progress; bool expand; };
    const Shot shots[] = {
        {L"01-收起态", 1.0, false},
        {L"02-动画中(progress=0.5)", 0.5, true},
        {L"03-展开完成", 1.0, true},
    };
    int written = 0;
    for (const auto& s : shots) {
      if (s.expand) {
        widget.SetExpanded(true);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      } else {
        widget.SetExpanded(false);
        while (widget.animating()) { widget.TickAnimation(); Sleep(1); }
      }
      RenderSurface surf;
      if (!widget.RenderToSurface(s.progress, &surf)) {
        gate.Check(L"渲染到缓冲（定序截图）", false, std::wstring(L"失败: ") + s.name);
        continue;
      }
      const std::wstring png = dir + L"\\expand-" + s.name + L".png";
      if (Renderer::SavePng(png, surf)) {
        ++written;
        gate.Row(L"     已写 " + png + L" (" + std::to_wstring(surf.w) + L"x" +
            std::to_wstring(surf.h) + L")");
      } else {
        gate.Check(L"写 PNG（定序截图）", false, png);
      }
    }
    gate.Check(L"定序截图 3 张全部落盘", written == 3, L"written=" + std::to_wstring(written));

    // 三张图的"内容量"必须递增（动画中应介于收起与展开之间）——
    //   这正是"动画真的在动"的可判定证据，而不是三张一样的图。
    auto opaqueOf = [this](const std::wstring& path) -> long long {
      const std::wstring full = dir + L"\\expand-" + path;
      HANDLE h = CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) return -1;
      DWORD sz = GetFileSize(h, nullptr);
      CloseHandle(h);
      return (long long)sz;
    };
    const long long a = opaqueOf(L"01-收起态.png");
    const long long b = opaqueOf(L"02-动画中(progress=0.5).png");
    const long long c = opaqueOf(L"03-展开完成.png");
    gate.Row(L"     PNG 体积：收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) +
        L" 展开=" + std::to_wstring(c));
    gate.Check(L"展开完成 PNG 明显大于收起态（内容真的变多）", a > 0 && c > a * 2,
          L"收起=" + std::to_wstring(a) + L" 展开=" + std::to_wstring(c));
    gate.Check(L"动画中 PNG 介于收起与展开之间", a > 0 && b > a && b < c,
          L"收起=" + std::to_wstring(a) + L" 动画中=" + std::to_wstring(b) + L" 展开=" +
              std::to_wstring(c));
  }
}
}  // namespace mf::probe
