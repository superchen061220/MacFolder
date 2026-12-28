// MacFolder · probe/ProbeRender.cpp
// B4 切片 2 探针：`--test-render=<目录>`
//
// 为什么这样设计：
//   · 渲染器输出的是**内存里的预乘 BGRA**，所以本探针**不需要窗口、也不需要抓屏** ——
//     于是"圆角真的透明吗""图标真的画上了吗""文字真的排上了吗"全都变成**可断言的像素事实**，
//     而不是靠人眼看截图（也顺带完全避开附录 C.2 红线①与 KI-058 的"屏幕像素落盘"争议）。
//   · 退出码有意义：全部断言通过 → 0；任一不过 → 2。
//   · 内含**负向自证**：故意用错误的期望值跑同一断言函数，必须报红后回滚（门禁 0）。

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "common/Log.h"
#include "common/Util.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "probe/ProbeRender/Cases.h"
#include "probe/ProbeRender/Pixels.h"

namespace mf {
namespace {
using probe::render::IconPick;
// 取一批真实图标（走产品自己的 IconService，**按 DPI 传 dim** —— KI-070）
std::vector<IconPick> CollectIcons(const std::wstring& cacheDir, UINT dpi, int* okCount) {
  struct Src { const wchar_t* name; const wchar_t* path; };
  const Src srcs[] = {
      {L"记事本",   L"C:\\Windows\\System32\\notepad.exe"},
      {L"命令提示符", L"C:\\Windows\\System32\\cmd.exe"},
      {L"DirectX 诊断", L"C:\\Windows\\System32\\dxdiag.exe"},
      {L"字符映射表", L"C:\\Windows\\System32\\charmap.exe"},
      {L"注册表编辑器", L"C:\\Windows\\regedit.exe"},
      {L"Windows", L"C:\\Windows"},
      {L"用户目录", L"C:\\Users"},
      {L"资源管理器", L"C:\\Windows\\explorer.exe"},
      {L"一个很长的条目名称用来验证两行与末尾截断行为是否真的生效啊", L"C:\\Windows\\System32\\calc.exe"},
      {L"坏条目", L"C:\\no\\such\\target.exe"},   // 必然失败 → 用于缺失态
  };
  *okCount = 0;
  std::vector<IconPick> out;
  const int dim = (int)std::lround(96.0 * dpi / 96.0);   // 落屏 48 DIP → 2× 取图
  IconService svc(cacheDir);
  for (const auto& s : srcs) {
    IconResult r = svc.GetPng(s.path, dim);
    IconPick p;
    p.name = s.name;
    if (r.ok) {
      p.png = r.pngPath;
      ++(*okCount);
    } else {
      p.missing = GetFileAttributesW(s.path) == INVALID_FILE_ATTRIBUTES;
    }
    out.push_back(p);
  }
  IconPick fallback;
  fallback.name = L"无图标文档";
  fallback.missing = false;
  out.push_back(fallback);
  return out;
}

}  // namespace

int RunTestRender(const std::wstring& outDir, bool injectBreak) {
  probe::Gate gate(L"render");
  using probe::MakeRect;
  using probe::render::CountOpaque;
  Log::Info(L"test-render 开始，输出目录: " + outDir +
            (injectBreak ? L"（**破坏模式**：期望值被故意改错）" : L""));
  gate.table += L"# B4 test-render 判定表（渲染器像素自证；不抓屏、不落屏幕像素）\n";
  gate.table += L"# 口径: UI-v3 §3.1/§5（圆角 30/24、格子 92、图标 48、名称 11/14、失效徽标 #ffb020）\n";
  if (injectBreak) gate.table += L"# !! 破坏模式：圆角断言被故意反向 —— 本表必须报 FAIL\n";

  Renderer renderer;
  if (!renderer.Init()) {
    gate.Check(L"Renderer 初始化（D2D/DWrite/WIC）", false, L"Init 失败");
    gate.Row(std::wstring(L"结论: fail"));
    return 2;
  }
  gate.Check(L"Renderer 初始化（D2D/DWrite/WIC）", true, L"");

  const std::wstring dir = outDir.empty() ? L"render-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring iconDir = dir + L"\\icons";
  int iconOk = 0;
  std::vector<IconPick> icons = CollectIcons(iconDir, 96, &iconOk);
  gate.Check(L"取到足够真实图标（≥4）", iconOk >= 4,
        L"成功=" + std::to_wstring(iconOk) + L"/" + std::to_wstring(icons.size()));

  // 合成一个"无 clamp 干扰"的工作区：锚点取 (100,100)，向下展开时面板远不触边
  const RECT anchor = MakeRect(100, 100, 96, 96);

  probe::render::Cases suite{gate, renderer, dir, icons, anchor};
  suite.StateMatrix(injectBreak);
  suite.Subpixel();
  suite.Theme();
  suite.GlassControls();
  suite.PagingAndHover();
  suite.Backdrop();
  suite.Refraction();
  suite.Bubbles(outDir);
  suite.Shadow(outDir);

  // ---- 负向自证（门禁 0）----
  gate.Row(L"\n## 负向自证");
  {
    const int savedBad = gate.bad;
    const int savedChecks = gate.checks;
    RenderSurface empty;
    gate.Check(L"[自证] 空画布也应该有 >0 个不透明像素（故意错）", CountOpaque(empty, 0, 0, 10, 10) > 0,
          L"负向用例");
    const bool caught = (gate.bad == savedBad + 1);
    gate.bad = savedBad;
    gate.checks = savedChecks;
    gate.Check(L"负向自证：错误期望值确实被判红", caught, caught ? L"已报红" : L"未报红（夹具不可信！）");
  }

  const int realBad = gate.bad;
  gate.Row(L"\n## 汇总");
  gate.Row(L"checks=" + std::to_wstring(gate.checks) + L" fail=" + std::to_wstring(realBad));
  gate.Row(std::wstring(L"结论: ") + (realBad == 0 ? L"pass" : L"fail"));

  if (!outDir.empty()) {
    const std::wstring path = outDir + L"\\render-report.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      const std::string u8 = Narrow(gate.table);
      DWORD wrote = 0;
      WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr);
      CloseHandle(h);
      Log::Info(L"test-render 报告已写: " + path);
    }
  } else {
    Log::Info(gate.table);
  }

  Log::Info(L"test-render 完成 checks=" + std::to_wstring(gate.checks) + L" fail=" +
            std::to_wstring(realBad));
  renderer.Shutdown();
  return (realBad == 0) ? 0 : 2;
}

}  // namespace mf
