// MacFolder · probe/ProbeSettings.cpp
// B6b（2026-10-21）验收探针：`--test-settings=<目录>`
//
// 覆盖 A24 的**机器可判**部分（人工部分 = 截图矩阵与"哪一行别扭"的试用反馈）：
//   ① 三组 / 十二行的结构与文案：逐行对照 UI-v8 §5.1 A 表；"写而不读"必须带提示
//      （B7b-1 起只剩 coexist / portable 两处 —— theme 已由 SetThemeMode 消费）；
//   ② 逐字段读写往返 + **改即落盘**（每次改动后立刻重新 Load 校验）+ 重启保持；
//   ③ `glassStrength` 的 0–100 ↔ 0–1 **唯一换算点**（含越界收窄）；
//   ④ 定位矩阵：锚点在四角/边缘时，窗口始终完整落在 rcWork 内（先右侧、再左翻、最后 clamp）；
//   ⑤ 三入口：托盘 6 项里有"设置"、面板 7 项里有"设置"、收起态图标右键的菜单分派 = **面板菜单**
//      （这条同时钉住 UI-v8 §5「收起态与面板菜单同源」）。
//
// 纪律：不注入键鼠（点击走 `ClickAt`，与产品 WM_LBUTTONDOWN 同一条路径）；
//       不写真实配置（沙箱目录）；不动注册表（自启只改内存字段，落盘由回调负责）。
// 退出码：0 = 全过；2 = 有 FAIL。`--test-settings-break` = 门禁 0（故意把期望改错）。

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app/Autostart.h"
#include "app/TrayHost.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/ProbeGate.h"
#include "probe/Probes.h"
#include "ui/FolderWindow.h"
#include "ui/SettingsWindow.h"

namespace mf {
namespace {

probe::Gate g_gate(L"b6b");
std::wstring& g_table = g_gate.table;
int& g_checks = g_gate.checks;
int& g_bad = g_gate.bad;

void Row(const std::wstring& s) { g_gate.Row(s); }

void Check(const std::wstring& name, bool cond, const std::wstring& detail = L"") {
  g_gate.Check(name, cond, detail);
}

bool WriteReport(const std::wstring& dir, const std::wstring& file, const std::wstring& text) {
  return g_gate.Write(dir, file, text);
}

std::wstring MakeSandbox(const wchar_t* tag) {
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  wchar_t buf[MAX_PATH]{};
  _snwprintf_s(buf, _TRUNCATE, L"%smf-b6b-%s-%lu-%lld", tmp, tag, GetCurrentProcessId(),
               (long long)GetTickCount64());
  CreateDirectoryW(buf, nullptr);
  return buf;
}

bool RectInside(const RECT& r, const RECT& outer) {
  return r.left >= outer.left && r.top >= outer.top && r.right <= outer.right &&
         r.bottom <= outer.bottom;
}

// 展开态里找一个"落在条目格上"的点（供右键分派断言用；没有公开的格矩形读数）
bool FindCellPoint(FolderWindow* w, POINT* out) {
  const RECT r = w->rect();
  for (int y = r.top; y < r.bottom; y += 6) {
    for (int x = r.left; x < r.right; x += 6) {
      if (w->HitTestPart(POINT{x, y}) == FolderWindow::HitPart::Cell) {
        if (out) *out = POINT{x, y};
        return true;
      }
    }
  }
  return false;
}

}  // namespace

int RunTestSettings(const std::wstring& outDir, bool injectBreak) {
  g_bad = 0;
  g_checks = 0;
  g_table.clear();
  const std::wstring dir = outDir.empty() ? L"settings-out" : outDir;
  CreateDirectoryW(dir.c_str(), nullptr);
  Log::Info(L"test-settings 开始，输出目录: " + dir + (injectBreak ? L"（破坏模式）" : L""));
  g_table += L"# B6b test-settings 判定表（A24：三组结构 / 逐字段往返 / 定位 clamp / 三入口）\n";
  if (injectBreak) g_table += L"> 破坏模式：故意把面板宽度写错（396 → 400），用于证明判定表会红\n";

  const std::wstring sandbox = MakeSandbox(L"settings");
  const std::wstring cfgPath = sandbox + L"\\folders.json";
  ConfigStore store;
  store.path = cfgPath;
  std::wstring err;
  store.Load(&err);

  int changed = 0;
  int previewed = 0;
  std::vector<std::wstring> changedFields;
  int openedDir = 0;
  // X-05（2026-12-22）：`onChanged` 现在返回"是否落盘成功"；探针用开关注入失败。
  bool injectSaveFail = false;
  SettingsWindow win;
  SettingsWindow::Deps deps;
  deps.store = &store;
  deps.onChanged = [&store, &changed, &changedFields, &err, &injectSaveFail](SettingField field) {
    ++changed;
    changedFields.push_back(SettingFieldName(field));
    if (injectSaveFail) return false;   // 模拟落盘失败（只读配置 / 磁盘满）
    return store.SaveAtomic(&err);      // 与 main 的"改即落盘"同一条语义
  };
  deps.onPreview = [&previewed](SettingField) { ++previewed; };
  deps.onOpenDataDir = [&openedDir]() { ++openedDir; };
  const bool created = win.Create(GetModuleHandleW(nullptr), std::move(deps));
  Check(L"B6b 设置窗口创建", created);
  if (!created) {
    WriteReport(dir, L"B6b-test-settings.md", g_table);
    return 2;
  }
  // D74（2026-10-25 用户要求）：产品任何窗口都必须能被截图/录屏拍到。
  //   WDA_EXCLUDEFROMCAPTURE 会让窗口从截图与录屏中整块消失 ⇒ 必须为 WDA_NONE。
  {
    DWORD aff = 0;
    const bool got = GetWindowDisplayAffinity(win.hwnd(), &aff) != FALSE;
    Check(L"D74 设置窗可被截图（WDA_NONE）", got && aff == WDA_NONE,
          L"aff=" + std::to_wstring(aff));
  }

  // ---- ① 结构：3 组 / 12 行 / 两处"写而不读"（B7b-1 起 theme 出列；glass 早已生效）----
  {
    const auto& groups = SettingsWindow::GroupTitles();
    Check(L"A24 分组 = 3 组（外观/行为/数据）",
          groups.size() == 3 && groups[0] == L"外观" && groups[1] == L"行为" &&
              groups[2] == L"数据");
    const auto& labels = SettingsWindow::RowLabels();
    const wchar_t* want[] = {L"主题", L"折射强度", L"背景模糊", L"玻璃不透明度", L"白纱",
                             L"默认网格容量", L"自定义网格", L"窗口模式", L"启动后收起", L"全局热键",
                             L"开机自启", L"同类工具共存提示", L"数据目录", L"便携模式"};
    Check(L"A24 行数 = 14（导出/导入按 F12 不渲染；含自定义网格与窗口模式）",
          labels.size() == 14, L"n=" + std::to_wstring(labels.size()));
    for (size_t i = 0; i < labels.size() && i < 14; ++i) {
      Check(L"A24 行文案[" + std::to_wstring(i) + L"]", labels[i] == want[i], labels[i]);
    }
    // 只剩 coexist / portable 两处“写而不读”。
    bool writeOnlyOk = SettingsWindow::RowIsWriteOnly(SettingsWindow::kRowCoexist) &&
                       SettingsWindow::RowIsWriteOnly(SettingsWindow::kRowPortable);
    for (int i = 0; i < SettingsWindow::kRowCount; ++i) {
      if (i == SettingsWindow::kRowCoexist || i == SettingsWindow::kRowPortable) continue;
      writeOnlyOk = writeOnlyOk && !SettingsWindow::RowIsWriteOnly(i);
    }
    Check(L"KI-084 两处「写而不读」被标注（coexist/portable）", writeOnlyOk);
    bool hintOk = true;
    for (int i : {SettingsWindow::kRowCoexist, SettingsWindow::kRowPortable}) {
      hintOk = hintOk && SettingsWindow::RowHints(i).find(L"写而不读") != std::wstring::npos;
    }
    Check(L"KI-084 提示文案含「写而不读」", hintOk);
    // B7b-1 反向断言：主题行**不许**再写"写而不读"，且必须写明三档（浅/深/跟随系统）。
    //   否则面板会把"已生效"说成"没接"（D67 折射强度那次过期标注的同族）。
    const std::wstring themeHint = SettingsWindow::RowHints(0);
    Check(L"B7b-1 主题行不再标「写而不读」",
          themeHint.find(L"写而不读") == std::wstring::npos, themeHint);
    Check(L"B7b-1 主题行写明三档（浅色/深色/跟随系统）",
          themeHint.find(L"浅色") != std::wstring::npos &&
              themeHint.find(L"深色") != std::wstring::npos &&
              themeHint.find(L"跟随系统") != std::wstring::npos,
          themeHint);
  }

  // ---- 布局与显示 ----
  RECT anchor{760, 300, 856, 396};
  RECT work{0, 0, 1920, 1080};
  win.ShowAt(anchor, work, 96);
  const RECT wr = win.ComputeWindowRect(anchor, win.windowWidthPxForTest(),
                                        win.windowHeightPxForTest(), work);
  Check(L"UI-5 宽 = 396 DIP（96dpi ⇒ 396px）",
        win.windowWidthPxForTest() == (injectBreak ? 400 : 396),
        std::to_wstring(win.windowWidthPxForTest()));
  Check(L"A24 窗口高 = 三组十行的实际累计（>400px）", win.windowHeightPxForTest() > 400,
        std::to_wstring(win.windowHeightPxForTest()));
  {
    bool ordered = true, inside = true;
    int prevBottom = 0;
    for (int i = 0; i < win.rowCountForTest(); ++i) {
      const RECT r = win.rowRectForTest(i);
      ordered = ordered && r.top >= prevBottom && r.bottom > r.top;
      inside = inside && r.left >= 0 && r.right <= win.windowWidthPxForTest() &&
               r.bottom <= win.windowHeightPxForTest();
      prevBottom = r.bottom;
    }
    Check(L"A24 十行自上而下不重叠且都在窗口内", ordered && inside);
  }

  // ---- 面板自证图（B6b 产出：三组面板截图；浅/深变体待 B7b 主题生效）----
  {
    const std::wstring p96 = dir + L"\\B6b-settings-96dpi.png";
    Check(L"B6b 面板 PNG 导出（96dpi）", win.SavePngForTest(p96), p96);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    const bool gotAttr = GetFileAttributesExW(p96.c_str(), GetFileExInfoStandard, &fa) != FALSE;
    const unsigned long long pngSize = gotAttr ? ((unsigned long long)fa.nFileSizeHigh << 32) |
                                                      fa.nFileSizeLow
                                                : 0ull;
    // ⚠ 先算再断言：`Check(name, cond, detail)` 的实参求值顺序未指定，
    //   把 detail 写成"读 fa"会在 cond 之前被求值 ⇒ 证据里印出 size=0（本轮实测踩到）
    Check(L"B6b PNG 非空（>10KB）", gotAttr && pngSize > 10240,
          L"size=" + std::to_wstring(pngSize));
    const int corner = win.cornerAlphaForTest();
    Check(L"B6b 圆角外侧透明（(0,0) alpha ≈ 0）", corner >= 0 && corner < 8,
          L"alpha=" + std::to_wstring(corner));
    // 2026-12-29：设置弹窗磨砂玻璃材质自检（半透明区间 + 方向性高光边）
    {
      uint8_t bgPx[4]{}, topEdge[4]{}, botEdge[4]{};
      const int w96 = win.windowWidthPxForTest();
      const int h96 = win.windowHeightPxForTest();
      const bool gotPx = win.pixelBgraForTest(w96 / 2, 10, bgPx) &&
                         win.pixelBgraForTest(w96 / 2, 1, topEdge) &&
                         win.pixelBgraForTest(w96 / 2, h96 - 2, botEdge);
      const int topLum = (int)(0.114 * topEdge[0] + 0.587 * topEdge[1] + 0.299 * topEdge[2]);
      const int botLum = (int)(0.114 * botEdge[0] + 0.587 * botEdge[1] + 0.299 * botEdge[2]);
      Check(L"设置窗磨砂玻璃：主体呈半透明雾面（190 ≤ alpha ≤ 245）",
            gotPx && bgPx[3] >= 190 && bgPx[3] <= 245,
            L"alpha=" + std::to_wstring((int)bgPx[3]));
      Check(L"设置窗方向高光边：顶缘镜面反光亮于底缘",
            gotPx && topLum > botLum,
            L"topLum=" + std::to_wstring(topLum) + L" botLum=" + std::to_wstring(botLum));
    }
    // 150% DPI：尺寸应等比放大（396 → 594）
    win.ShowAt(anchor, work, 144);
    Check(L"B6b 150% DPI 宽度等比（594px）",
          win.windowWidthPxForTest() == (injectBreak ? 600 : 594),
          std::to_wstring(win.windowWidthPxForTest()));
    Check(L"B6b 面板 PNG 导出（144dpi）", win.SavePngForTest(dir + L"\\B6b-settings-144dpi.png"));
    // P2-B：DPI 变化会 ReleaseText 重建整套文本格式 ⇒ "…" 截断必须重设到**新的**
    //   fValueRight。旧实现只判 `ellipsis` 对象在不在，重建后被整块跳过，长路径退化成
    //   硬截断。142dpi→96dpi 两次重建都验一遍。
    Check(L"P2-B 144dpi 重建后右侧格式仍带省略号", win.valueRightTrimmedForTest());
    win.ShowAt(anchor, work, 96);   // 回到 96dpi，后续断言按 96 口径
    Check(L"P2-B 回到 96dpi 后右侧格式仍带省略号", win.valueRightTrimmedForTest());
  }

  // ---- ② 逐字段读写往返（改即落盘）----
  {
    changed = 0;
    Check(L"A24 主题 → light", win.SetValue(SettingsWindow::kRowTheme, 1) &&
                                   store.cfg.settings.theme == L"light",
          store.cfg.settings.theme);
    Check(L"A24 主题 → auto", win.SetValue(SettingsWindow::kRowTheme, 2) &&
                                  store.cfg.settings.theme == L"auto");
    Check(L"A24 主题 → dark", win.SetValue(SettingsWindow::kRowTheme, 0) &&
                                  store.cfg.settings.theme == L"dark");
    Check(L"A24 网格 → 4x4", win.SetValue(SettingsWindow::kRowGrid, 1) &&
                                 store.cfg.settings.grid == L"4x4",
          store.cfg.settings.grid);
    Check(L"A24 网格 → 5x4", win.SetValue(SettingsWindow::kRowGrid, 2) &&
                                 store.cfg.settings.grid == L"5x4");
    {
      // 4 段网格容量：点第 4 段「自定义」切入自定义网格，再通过步进控件调节列/行
      const RECT gr = win.rowRectForTest(SettingsWindow::kRowGrid);
      const int gy = (gr.top + gr.bottom) / 2;
      win.ClickAt(POINT{gr.right - 20, gy});
      Check(L"网格容量第 4 段「自定义」生效",
            win.ValueOf(SettingsWindow::kRowGrid) == 3 && store.cfg.settings.grid == L"4x3",
            store.cfg.settings.grid);

      const RECT cr = win.rowRectForTest(SettingsWindow::kRowCustomGrid);
      const int cy = (cr.top + cr.bottom) / 2;
      const int beforeChg = changed;
      const bool labelHit = win.ClickAt(POINT{cr.left + 2, cy});
      Check(L"自定义网格点标签区不改值",
            labelHit && store.cfg.settings.grid == L"4x3" && changed == beforeChg);

      // 步进控件：[列 - (168..146) | 4列 | + (110..88)] gap 8 [行 - (80..58) | 3行 | + (22..0)]
      win.ClickAt(POINT{cr.right - 98, cy});   // 列 + → 5x3
      win.ClickAt(POINT{cr.right - 10, cy});   // 行 + → 5x4（仍留在自定义编辑态）
      const bool afterStep = (store.cfg.settings.grid == L"5x4") &&
                             (win.ValueOf(SettingsWindow::kRowGrid) == 3);
      win.ClickAt(POINT{cr.right - 98, cy});   // 列 + → 6x4
      Check(L"自定义网格步进点击列+/行+生效且保持自定义态",
            afterStep && store.cfg.settings.grid == L"6x4", store.cfg.settings.grid);

      // 边界夹取与键盘方向键
      win.StepCustomGrid(10, 10);              // 夹到 8x6
      const bool clampedMax = (store.cfg.settings.grid == L"8x6");
      win.HandleKeyDown(VK_LEFT);              // 7x6
      win.HandleKeyDown(VK_DOWN);              // 7x5
      Check(L"自定义网格越界夹取到 8x6 且键盘方向键可步进",
            clampedMax && store.cfg.settings.grid == L"7x5", store.cfg.settings.grid);
      win.SetValue(SettingsWindow::kRowGrid, 2);  // 复位 5x4 以匹配后续既有断言
    }
    Check(L"窗口模式 → fixed", win.SetValue(SettingsWindow::kRowWindowMode, 1) &&
                                   store.cfg.settings.windowMode == L"fixed" &&
                                   win.ValueOf(SettingsWindow::kRowWindowMode) == 1,
          store.cfg.settings.windowMode);
    {
      const RECT mr = win.rowRectForTest(SettingsWindow::kRowWindowMode);
      const int my = (mr.top + mr.bottom) / 2;
      // 点击标签区不改值
      const int beforeChg = changed;
      const bool labelHit = win.ClickAt(POINT{mr.left + 2, my});
      Check(L"窗口模式点标签区不改值",
            labelHit && store.cfg.settings.windowMode == L"fixed" && changed == beforeChg);
      // 2 段分段控件：右半段 = 固定，左半段 = 缩放（总宽 168px@96dpi，每段 84px）
      win.ClickAt(POINT{mr.right - 126, my});
      Check(L"窗口模式点击左半段 → zoom", store.cfg.settings.windowMode == L"zoom",
            store.cfg.settings.windowMode);
      win.ClickAt(POINT{mr.right - 42, my});
      Check(L"窗口模式点击右半段 → fixed", store.cfg.settings.windowMode == L"fixed",
            store.cfg.settings.windowMode);
      // 键盘 Space 按 2 段循环（fixed → zoom → fixed）
      win.HandleKeyDown(VK_SPACE);
      const bool after1 = (store.cfg.settings.windowMode == L"zoom");
      win.HandleKeyDown(VK_SPACE);
      const bool after2 = (store.cfg.settings.windowMode == L"fixed");
      Check(L"窗口模式键盘 Space 两段循环", after1 && after2, store.cfg.settings.windowMode);
    }
    Check(L"A24 启动后收起 → on", win.SetValue(SettingsWindow::kRowCollapse, 1) &&
                                      store.cfg.settings.collapseAfterLaunch);
    Check(L"A24 自启 → on（仅内存；注册表由 main 的副作用负责）",
          win.SetValue(SettingsWindow::kRowAutostart, 1) && store.cfg.settings.autostart);
    Check(L"A24 共存提示 → off", win.SetValue(SettingsWindow::kRowCoexist, 0) &&
                                     !store.cfg.settings.coexistWarn);
    Check(L"A24 便携模式 → on", win.SetValue(SettingsWindow::kRowPortable, 1) &&
                                    store.cfg.settings.portable);
    Check(L"A24 热键 → Ctrl+Shift+F5", win.SetHotkeyText(L"ctrl+shift+f5") &&
                                           store.cfg.settings.hotkey == L"Ctrl+Shift+F5",
          store.cfg.settings.hotkey);
    Check(L"A24 非法热键被拒绝且不改值", !win.SetHotkeyText(L"Space") &&
                                            store.cfg.settings.hotkey == L"Ctrl+Shift+F5");

    // 幂等：同值再设一次不应触发落盘回调
    const int before = changed;
    Check(L"A24 同值不重复落盘", !win.SetValue(SettingsWindow::kRowTheme, 0) && changed == before);

    // 数据目录行：只读 + 打开目录按钮（走同一条 ClickAt 路径）
    const RECT rr = win.rowRectForTest(SettingsWindow::kRowDataDir);
    Check(L"A24 数据目录「打开目录」可点击",
          win.ClickAt(POINT{rr.right - 10, (rr.top + rr.bottom) / 2}) && openedDir == 1);
  }

  // ---- ③ glassStrength 的唯一换算点 ----
  {
    win.SetValue(SettingsWindow::kRowGlass, 0);
    Check(L"A24 滑块 0 → 0.0", std::fabs(store.cfg.settings.glassStrength - 0.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowGlass, 37);
    Check(L"A24 滑块 37 → 0.37", std::fabs(store.cfg.settings.glassStrength - 0.37) < 1e-9,
          std::to_wstring(store.cfg.settings.glassStrength));
    win.SetValue(SettingsWindow::kRowGlass, 100);
    Check(L"A24 滑块 100 → 1.0", std::fabs(store.cfg.settings.glassStrength - 1.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowGlass, 260);
    Check(L"A24 越界收窄到 100 → 1.0", std::fabs(store.cfg.settings.glassStrength - 1.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowGlass, -20);
    Check(L"A24 越界收窄到 0 → 0.0", std::fabs(store.cfg.settings.glassStrength - 0.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowGlass, 50);
    Check(L"A24 读回 50", win.ValueOf(SettingsWindow::kRowGlass) == 50,
          std::to_wstring(win.ValueOf(SettingsWindow::kRowGlass)));
    // ---- G4：GPU 玻璃三滑块（背景模糊恢复 + 不透明度/白纱新增）的唯一换算点 ----
    win.SetValue(SettingsWindow::kRowOpacity, 0);
    Check(L"G4 不透明度 0 → 0.0", std::fabs(store.cfg.settings.glassOpacity - 0.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowOpacity, 68);
    Check(L"G4 不透明度 68 → 0.68", std::fabs(store.cfg.settings.glassOpacity - 0.68) < 1e-9);
    Check(L"G4 不透明度读回 68", win.ValueOf(SettingsWindow::kRowOpacity) == 68);
    win.SetValue(SettingsWindow::kRowOpacity, 100);
    Check(L"G4 不透明度 100 → 1.0", std::fabs(store.cfg.settings.glassOpacity - 1.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowOpacity, 68);   // 复位默认档

    win.SetValue(SettingsWindow::kRowVeil, 50);
    Check(L"G4 白纱 50 → 0.5", std::fabs(store.cfg.settings.veilStrength - 0.5) < 1e-9);
    Check(L"G4 白纱读回 50", win.ValueOf(SettingsWindow::kRowVeil) == 50);
    win.SetValue(SettingsWindow::kRowVeil, 0);
    Check(L"G4 白纱 0 → 0.0（无白雾）", std::fabs(store.cfg.settings.veilStrength - 0.0) < 1e-9);
    win.SetValue(SettingsWindow::kRowVeil, 50);      // 复位默认档

    win.SetValue(SettingsWindow::kRowBlur, 37);
    Check(L"G4 背景模糊 37 → 0.37", std::fabs(store.cfg.settings.backdropBlur - 0.37) < 1e-9);
    win.SetValue(SettingsWindow::kRowBlur, 60);      // 复位默认档
  }

  // ---- ③ 后半：命中区必须与绘制区一致（2026-11-01 回归）----
  //   修前 `ActivateRow` 对滑块/分段**没有控件左界**：点在这一行左侧的标签文字上
  //   （视觉上不是控件）也会走换算，负值被 clamp 成 0 ⇒ 玻璃强度被静默写成 0 并**立即落盘**。
  {
    const double beforeValue = store.cfg.settings.glassStrength;
    const int beforeChanged = changed;
    const RECT rr = win.rowRectForTest(SettingsWindow::kRowGlass);
    const bool hit = win.ClickAt(POINT{rr.left + 2, (rr.top + rr.bottom) / 2});
    Check(L"A24 命中区前置：标签区点击确实落在该行内", hit);
    Check(L"A24 点滑块行标签区不改值（命中区 == 绘制区）",
          beforeValue > 0.01 &&
              std::fabs(store.cfg.settings.glassStrength - beforeValue) < 1e-9 &&
              changed == beforeChanged,
          L"before=" + std::to_wstring(beforeValue) + L" after=" +
              std::to_wstring(store.cfg.settings.glassStrength));
  }

  // ---- ③ 后半之三：Toggle 命中区必须与绘制区一致（2026-12-10，B-2）----
  //   修前 `ActivateRow` 的 Toggle 分支**没有控件左界**：点这一行左侧的标签/提示文字也会
  //   翻转开关并立即落盘（绘制区只有 40×23 DIP，命中区是整行 38 DIP × 全宽）。
  //   Segment / Slider 已于 2026-11-01 补过下界，Toggle 是漏修的第三类。
  //   ⚠ 断言必须**先证明"点在行内"**（`hit`），否则"没改值"可能只是因为点到了行外。
  {
    // 四个 Toggle 行全查（启动后收起 / 开机自启 / 共存提示 / 便携模式），不只是抽样一个。
    const int toggleRows[] = {SettingsWindow::kRowCollapse, SettingsWindow::kRowAutostart,
                              SettingsWindow::kRowCoexist, SettingsWindow::kRowPortable};
    bool allHit = true, noneChanged = true;
    std::wstring detail;
    for (int row : toggleRows) {
      const RECT rr = win.rowRectForTest(row);
      const int before = changed;
      const bool hit = win.ClickAt(POINT{rr.left + 2, (rr.top + rr.bottom) / 2});
      allHit = allHit && hit;
      if (changed != before) {
        noneChanged = false;
        detail += L" row" + std::to_wstring(row) + L" 落盘=" + std::to_wstring(changed - before);
      }
    }
    Check(L"B-2 前置：四个 Toggle 行的标签区点击都确实落在行内", allHit);
    Check(L"B-2 点 Toggle 行标签区不改值、不落盘（命中区 == 绘制区）", noneChanged, detail);
    // 反向：点**开关本体**必须仍然能翻转（否则上面那条是"把功能关掉了"的假绿）。
    const RECT rr = win.rowRectForTest(SettingsWindow::kRowCollapse);
    const bool before = store.cfg.settings.collapseAfterLaunch;
    win.ClickAt(POINT{rr.right - 6, (rr.top + rr.bottom) / 2});
    Check(L"B-2 反向：点开关本体仍能翻转（不是把功能关掉换来的绿）",
          store.cfg.settings.collapseAfterLaunch != before,
          L"before=" + std::to_wstring(before ? 1 : 0) + L" after=" +
              std::to_wstring(store.cfg.settings.collapseAfterLaunch ? 1 : 0));
  }

  // ---- ③ 后半之四：C-1「启动后收起」必须有提示文案（2026-12-10）----
  //   修前 `RowHints` 无 `case kRowCollapse` ⇒ 落到 `default` 返回空串，
  //   它是唯一有行为语义却无提示的开关行。
  {
    const std::wstring hint = SettingsWindow::RowHints(SettingsWindow::kRowCollapse);
    Check(L"C-1 「启动后收起」有提示文案（非空）", !hint.empty(), hint);
  }

  // ---- ③ 后半之二：滑块拖动只在松手时落盘（2026-11-01，KI-284）----
  //   修前 `WM_MOUSEMOVE` 每变 1 个整数就 onChanged → SaveAtomic（一次拖动最多 100 次写盘）。
  {
    const RECT rr = win.rowRectForTest(SettingsWindow::kRowGlass);
    const int before = changed;
    win.BeginSliderDrag(SettingsWindow::kRowGlass, rr.right - 6);
    const int afterBegin = changed;
    // ⚠ 2026-11-30（P2-C）：这里**必须走默认 `commit = true`**。
    //   旧写法显式传 `commit=false`，测的是"调用方自觉传 false"——而产品真正的拖动路径
    //   （`WM_MOUSEMOVE` → `ActivateRow`）用的正是默认值 ⇒ 缺陷完美绕过这条断言。
    //   SetValue 仅对当前拖动行强制 commit=false，这里才测得到。
    win.SetValue(SettingsWindow::kRowGlass, 23);   // 模拟拖动中（默认 commit=true）
    const int afterMove = changed;
    win.EndSliderDrag();
    const int afterEnd = changed;
    Check(L"A24 拖动中不落盘（逐帧只预览）", afterBegin == before && afterMove == before,
          L"begin=" + std::to_wstring(afterBegin - before) + L" move=" +
              std::to_wstring(afterMove - before));
    Check(L"A24 松手时落盘一次，且最终值生效",
          afterEnd == before + 1 && std::fabs(store.cfg.settings.glassStrength - 0.23) < 1e-9,
          L"callback=" + std::to_wstring(afterEnd - before) + L" value=" +
              std::to_wstring(store.cfg.settings.glassStrength));
    win.SetValue(SettingsWindow::kRowGlass, 50);   // 复位默认档
  }

  // N-07：只走面板的交互函数，回调只保存临时配置，不触碰真实自启项或注册热键。
  {
    using W = SettingsWindow;
    const RECT rr = win.rowRectForTest(W::kRowBlur);
    const bool initial = store.cfg.settings.autostart;
    const int blur = win.ValueOf(W::kRowBlur);
    changedFields.clear();
    win.ClickAt(POINT{rr.left + 2, (rr.top + rr.bottom) / 2});  // 焦点定位到模糊滑块
    win.BeginSliderDrag(W::kRowBlur, rr.right - 6);
    win.SetValue(W::kRowBlur, 27);
    for (int i = W::kRowBlur; i < W::kRowAutostart; ++i) win.HandleKeyDown(VK_TAB);
    Check(L"N-07 Tab 离开滑块时先提交一次，并释放捕获",
          changedFields == std::vector<std::wstring>{L"backdropBlur"} && GetCapture() != win.hwnd());
    win.HandleKeyDown(VK_SPACE);
    win.EndSliderDrag();  // 原本的鼠标松开不能再次提交
    Check(L"N-07 空格切换自启触发独立回调",
          changedFields == std::vector<std::wstring>{L"backdropBlur", L"autostart"} &&
          store.cfg.settings.autostart != initial);
    ConfigStore re;
    re.path = cfgPath;
    Check(L"N-07 两个字段均已保存", re.Load(&err) && re.cfg.settings.autostart != initial &&
          std::fabs(re.cfg.settings.backdropBlur - 0.27) < 1e-9);
    win.SetValue(W::kRowAutostart, initial ? 1 : 0);
    win.SetValue(W::kRowBlur, blur);

    const auto hotkey = store.cfg.settings.hotkey;
    changedFields.clear();
    win.BeginSliderDrag(W::kRowBlur, rr.right - 6);
    win.SetValue(W::kRowBlur, 31);
    win.SetHotkeyText(L"ctrl+shift+f8");
    win.EndSliderDrag();
    Check(L"N-07 热键提交前先结束滑块预览",
          changedFields == std::vector<std::wstring>{L"backdropBlur", L"hotkey"});
    win.SetHotkeyText(hotkey);
    win.SetValue(W::kRowBlur, blur);

    // 跨行提交失败时，两个设置应各自回滚，不能把另一个字段带入下一次保存。
    changedFields.clear();
    injectSaveFail = true;
    win.BeginSliderDrag(W::kRowBlur, rr.right - 6);
    win.SetValue(W::kRowBlur, 42);
    const bool toggled = win.SetValue(W::kRowAutostart, initial ? 0 : 1);
    win.EndSliderDrag();
    injectSaveFail = false;
    Check(L"N-07 跨行写入失败时滑块与开关均恢复原值", !toggled &&
          changedFields == std::vector<std::wstring>{L"backdropBlur", L"autostart"} &&
          win.ValueOf(W::kRowBlur) == blur && store.cfg.settings.autostart == initial);
  }

  // ---- ③ 后半之五：X-05 落盘失败必须回滚内存值（2026-12-22）----
  //   修前 `onChanged` 返回 void：落盘失败时内存保留新值、面板显示新值（热键/自启其实
  //   从未生效），而之后任意一次落盘成功会把失败值一并写进磁盘 —— 与"重启后恢复原值"相反。
  {
    injectSaveFail = false;
    const std::wstring baseTheme = store.cfg.settings.theme;
    const std::wstring baseHotkey = store.cfg.settings.hotkey;
    const bool baseAutostart = store.cfg.settings.autostart;

    injectSaveFail = true;
    const bool r1 = win.SetValue(SettingsWindow::kRowTheme, baseTheme == L"light" ? 0 : 1);
    Check(L"X-05 落盘失败：SetValue 返回 false（本次改动被撤销）", !r1);
    Check(L"X-05 落盘失败：内存 theme 回滚为上次成功落盘的值",
          store.cfg.settings.theme == baseTheme, store.cfg.settings.theme);
    Check(L"X-05 落盘失败：面板读数与内存一致（ValueOf 回到原值）",
          win.ValueOf(SettingsWindow::kRowTheme) == (baseTheme == L"light" ? 1 : 0),
          std::to_wstring(win.ValueOf(SettingsWindow::kRowTheme)));

    const bool r2 = win.SetHotkeyText(L"ctrl+alt+f9");
    Check(L"X-05 落盘失败：热键回滚（从未注册，面板也不得显示新值）",
          !r2 && store.cfg.settings.hotkey == baseHotkey, store.cfg.settings.hotkey);

    const bool r3 = win.SetValue(SettingsWindow::kRowAutostart, baseAutostart ? 0 : 1);
    Check(L"X-05 落盘失败：自启回滚（注册表未被触碰）",
          !r3 && store.cfg.settings.autostart == baseAutostart,
          store.cfg.settings.autostart ? L"on" : L"off");

    // 关键回归：之后一次**成功**落盘不得把失败值带进磁盘
    injectSaveFail = false;
    win.SetValue(SettingsWindow::kRowGrid, 1);   // 4x4，成功落盘
    ConfigStore re;
    re.path = cfgPath;
    std::wstring e2;
    const bool ok = re.Load(&e2);
    Check(L"X-05 后续成功落盘后重新载入成功", ok, e2);
    Check(L"X-05 失败值未被后续落盘带进磁盘（theme 仍是基线）",
          re.cfg.settings.theme == baseTheme, re.cfg.settings.theme);
    Check(L"X-05 失败值未被后续落盘带进磁盘（hotkey 仍是基线）",
          re.cfg.settings.hotkey == baseHotkey, re.cfg.settings.hotkey);
    Check(L"X-05 失败值未被后续落盘带进磁盘（autostart 仍是基线）",
          re.cfg.settings.autostart == baseAutostart,
          re.cfg.settings.autostart ? L"on" : L"off");
    win.SetValue(SettingsWindow::kRowGrid, 0);   // 复位 3x3
  }

  // ---- ③ 后半之六：B13-03 自启注册表与落盘事务协同（含原始快照无损回滚）----
  {
    ConfigStore asStore;
    asStore.path = sandbox + L"\\autostart-tx.json";
    asStore.cfg.settings.autostart = true;
    std::wstring asErr;
    asStore.SaveAtomic(&asErr);

    auto makeStrBytes = [](const std::wstring& s) {
      const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
      std::vector<BYTE> out(bytes);
      memcpy(out.data(), s.c_str(), bytes);
      return out;
    };

    AutostartSnapshot simReg{};
    simReg.existed = true;
    simReg.type = REG_SZ;
    simReg.data = makeStrBytes(Autostart::CurrentCommand());

    bool simAllowSave = true;
    bool simRegFail = false;
    bool simPersistFail = false;
    int regSetCalls = 0;
    int regRestoreCalls = 0;
    int persistCalls = 0;

    SettingsWindow asWin;
    SettingsWindow::Deps asDeps;
    asDeps.store = &asStore;
    asDeps.onChanged = [&](SettingField field) {
      if (field != SettingField::Autostart) return asStore.SaveAtomic(&asErr);
      const auto r = Autostart::ApplyWithPersist(
          simAllowSave, asStore.cfg.settings.autostart,
          [&]() {
            ++persistCalls;
            if (simPersistFail) return false;
            return asStore.SaveAtomic(&asErr);
          },
          [&](AutostartSnapshot* out, std::wstring*) {
            *out = simReg;
            return true;
          },
          [&](bool want, std::wstring* e) {
            ++regSetCalls;
            if (simRegFail) {
              if (e) *e = L"ERROR_ACCESS_DENIED";
              return false;
            }
            if (want) {
              simReg.existed = true;
              simReg.type = REG_SZ;
              simReg.data = makeStrBytes(Autostart::CurrentCommand());
            } else {
              simReg.existed = false;
              simReg.type = REG_SZ;
              simReg.data.clear();
            }
            return true;
          },
          [&](const AutostartSnapshot& snap, std::wstring*) {
            ++regRestoreCalls;
            simReg = snap;
            return true;
          });
      return r.ok;
    };
    const bool okCreate = asWin.Create(GetModuleHandleW(nullptr), std::move(asDeps));

    // 1) 注册表写/删失败：返回 false、不落盘、面板与内存回滚
    simRegFail = true;
    const bool rRegFail = okCreate && asWin.SetValue(SettingsWindow::kRowAutostart, 0);
    ConfigStore reload1;
    reload1.path = asStore.path;
    std::wstring le1;
    Check(L"B13-03 自启注册表失败：返回 false、不落盘且面板回滚",
          okCreate && !rRegFail && persistCalls == 0 && simReg.existed &&
          asStore.cfg.settings.autostart == true &&
          asWin.ValueOf(SettingsWindow::kRowAutostart) == 1 &&
          reload1.Load(&le1) && reload1.cfg.settings.autostart == true);

    // 2) 注册表成功但落盘失败：返回 false、注册表快照与面板均回滚
    simRegFail = false;
    simPersistFail = true;
    regSetCalls = 0;
    regRestoreCalls = 0;
    persistCalls = 0;
    const auto origData = simReg.data;
    const bool rPersistFail = okCreate && asWin.SetValue(SettingsWindow::kRowAutostart, 0);
    Check(L"B13-03 自启落盘失败：返回 false 且注册表与面板回滚原值",
          okCreate && !rPersistFail && persistCalls == 1 && regSetCalls == 1 &&
          regRestoreCalls == 1 && simReg.existed && simReg.type == REG_SZ &&
          simReg.data == origData && asStore.cfg.settings.autostart == true &&
          asWin.ValueOf(SettingsWindow::kRowAutostart) == 1);

    // 3) 只读降级态（!allowSave）：不触碰注册表且返回 false
    simPersistFail = false;
    simAllowSave = false;
    regSetCalls = 0;
    regRestoreCalls = 0;
    persistCalls = 0;
    const bool rReadOnly = okCreate && asWin.SetValue(SettingsWindow::kRowAutostart, 0);
    Check(L"B13-03 自启只读降级态：不触碰注册表且面板回滚",
          okCreate && !rReadOnly && regSetCalls == 0 && regRestoreCalls == 0 &&
          persistCalls == 0 && simReg.existed &&
          asStore.cfg.settings.autostart == true &&
          asWin.ValueOf(SettingsWindow::kRowAutostart) == 1);

    // 4) 非标准旧路径/带参自启值在落盘失败时无损恢复原始类型与字节（不得误删）
    simAllowSave = true;
    simPersistFail = false;
    asWin.SetValue(SettingsWindow::kRowAutostart, 0);   // 先正常关闭以测再次开启失败
    const auto customBytes = makeStrBytes(L"\"C:\\OldDir\\MacFolder.exe\" --minimized");
    simReg.existed = true;
    simReg.type = REG_EXPAND_SZ;
    simReg.data = customBytes;
    simPersistFail = true;
    regRestoreCalls = 0;
    const bool rCustomRollback = okCreate && asWin.SetValue(SettingsWindow::kRowAutostart, 1);
    Check(L"B13-03 非标准旧路径自启命令在落盘失败时无损恢复原类型与原值",
          okCreate && !rCustomRollback && regRestoreCalls == 1 && simReg.existed &&
          simReg.type == REG_EXPAND_SZ && simReg.data == customBytes &&
          asStore.cfg.settings.autostart == false &&
          asWin.ValueOf(SettingsWindow::kRowAutostart) == 0);
  }

  // ---- ③ 后半之七：Batch 14（B14-04 画刷失败兜底 / B14-05 滑块标签不误拖 / B14-06 同热键重绘）----
  {
    // B14-04：CreateSolidColorBrush 失败不崩溃，清理 RT/画刷并安排有界重绘重试，定时器触发后自动重建
    win.ResetRenderTargetForTest();
    win.InjectBrushCreateFailOnceForTest();
    const int p0 = win.paintCountForTest();
    win.PaintForTest();
    const bool safeOnFail = !win.hasRenderTargetForTest() &&
                            win.paintRetryScheduledForTest() &&
                            win.paintCountForTest() == p0;
    SendMessageW(win.hwnd(), WM_TIMER, SettingsWindow::kPaintRetryTimerId, 0);
    const bool recovered = win.hasRenderTargetForTest() &&
                           !win.paintRetryScheduledForTest() &&
                           win.paintCountForTest() == p0 + 1;
    Check(L"B14-04 D2D 画刷创建失败不崩溃且定时器有界重绘自动重建", safeOnFail && recovered,
          L"safe=" + std::to_wstring((int)safeOnFail) + L" recovered=" +
              std::to_wstring((int)recovered));

    // B14-05：点击滑块左侧标签区不得进入拖动、不得将小数四舍五入落盘；
    //         拖动滑块轨道时 WM_MOUSEMOVE 实时更新预览值但不落盘、松手才提交一次且提交值一致
    const double savedGlass = store.cfg.settings.glassStrength;
    store.cfg.settings.glassStrength = 0.456;
    const RECT gr = win.rowRectForTest(SettingsWindow::kRowGlass);
    const LPARAM labelPt = MAKELPARAM(gr.left + 8, (gr.top + gr.bottom) / 2);
    const int chBeforeLabel = changed;
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, labelPt);
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, labelPt);
    const bool labelUntouched =
        store.cfg.settings.glassStrength == 0.456 && changed == chBeforeLabel;

    const LPARAM trackStart = MAKELPARAM(gr.right - 20, (gr.top + gr.bottom) / 2);
    const LPARAM trackMove = MAKELPARAM(gr.right - 60, (gr.top + gr.bottom) / 2);
    const int chBeforeDrag = changed;
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, trackStart);
    const int valAfterDown = win.ValueOf(SettingsWindow::kRowGlass);
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, trackMove);
    const int valAfterMove = win.ValueOf(SettingsWindow::kRowGlass);
    const bool previewOnly = (changed == chBeforeDrag) && (valAfterMove < valAfterDown);
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, trackMove);
    const bool committedOnce =
        (changed == chBeforeDrag + 1) && (win.ValueOf(SettingsWindow::kRowGlass) == valAfterMove) &&
        (std::fabs(store.cfg.settings.glassStrength - valAfterMove / 100.0) < 1e-6);
    store.cfg.settings.glassStrength = savedGlass;
    store.SaveAtomic(&err);
    Check(L"B14-05 点击滑块标签不改小数不落盘，真拖动预览改值且松手提交一次",
          labelUntouched && previewOnly && committedOnce,
          L"label=" + std::to_wstring((int)labelUntouched) + L" down=" +
              std::to_wstring(valAfterDown) + L" move=" + std::to_wstring(valAfterMove) +
              L" commit=" + std::to_wstring((int)committedOnce));

    // B14-06：重复录制与当前相同的热键后必须退出录制态并触发重绘，且不重复落盘
    const RECT hr = win.rowRectForTest(SettingsWindow::kRowHotkey);
    win.ClickAt(POINT{hr.right - 6, (hr.top + hr.bottom) / 2});
    const bool enteredRec = win.recordingHotkey();
    const int pBeforeRec = win.paintCountForTest();
    const int chBeforeRec = changed;
    const bool sameApplied = win.CommitRecordedHotkey(store.cfg.settings.hotkey);
    Check(L"B14-06 重复录制相同热键退出录制态并重绘且不重复落盘",
          enteredRec && !sameApplied && !win.recordingHotkey() &&
          win.paintCountForTest() > pBeforeRec && changed == chBeforeRec,
          L"entered=" + std::to_wstring((int)enteredRec) + L" rec=" +
              std::to_wstring((int)win.recordingHotkey()) + L" paints=" +
              std::to_wstring(win.paintCountForTest() - pBeforeRec));
  }

  // ---- ② 后半：重启保持（重新 Load 同一份文件）----
  {
    ConfigStore re;
    re.path = cfgPath;
    const bool ok = re.Load(&err);
    Check(L"A24 重新载入成功", ok, err);
    const Settings& a = store.cfg.settings;
    const Settings& b = re.cfg.settings;
    const bool same = a.theme == b.theme && a.glassStrength == b.glassStrength &&
                      a.backdropBlur == b.backdropBlur &&
                      a.grid == b.grid && a.windowMode == b.windowMode &&
                      a.collapseAfterLaunch == b.collapseAfterLaunch &&
                      a.hotkey == b.hotkey && a.autostart == b.autostart &&
                      a.coexistWarn == b.coexistWarn && a.portable == b.portable;
    Check(L"A24 十字段重启保持", same,
          L"theme=" + b.theme + L" grid=" + b.grid + L" hotkey=" + b.hotkey +
              L" glass=" + std::to_wstring(b.glassStrength));
  }

  // ---- ④ 定位矩阵 ----
  {
    const int w = win.windowWidthPxForTest(), h = win.windowHeightPxForTest();
    const RECT work2{0, 0, 1920, 1080};
    const RECT center{800, 400, 896, 496};
    const RECT r1 = SettingsWindow::ComputeWindowRect(center, w, h, work2);
    Check(L"A18 空间充足 → 在挂件右侧（+56）", r1.left == center.right + 56 &&
                                                  r1.top == center.top - 96,
          L"(" + std::to_wstring(r1.left) + L"," + std::to_wstring(r1.top) + L")");

    const RECT rightEdge{1800, 400, 1896, 496};
    const RECT r2 = SettingsWindow::ComputeWindowRect(rightEdge, w, h, work2);
    Check(L"A18 右侧不够 → 翻转到左侧", r2.right == rightEdge.left - 56 &&
                                           RectInside(r2, work2),
          L"(" + std::to_wstring(r2.left) + L"," + std::to_wstring(r2.top) + L")");

    const RECT tiny{0, 0, 480, 720};   // G4：12 行面板高度 > 560，夹具加高保住"clamp 后完整可见"语义
    const RECT mid{200, 200, 296, 296};
    const RECT r3 = SettingsWindow::ComputeWindowRect(mid, w, h, tiny);
    Check(L"A18 两侧都不够 → 四边 clamp 后完整可见", RectInside(r3, tiny),
          L"(" + std::to_wstring(r3.left) + L"," + std::to_wstring(r3.top) + L")");

    bool allInside = true;
    for (const RECT& a : {RECT{0, 0, 96, 96}, RECT{1820, 0, 1916, 96},
                          RECT{0, 1000, 96, 1096}, RECT{1820, 1000, 1916, 1096},
                          RECT{1000, 500, 1096, 596}}) {
      allInside = allInside && RectInside(SettingsWindow::ComputeWindowRect(a, w, h, work2), work2);
    }
    Check(L"A18 四角 + 中央锚点全部不越界", allInside);
  }

  // ---- ⑤ 三入口（含收起态图标 → 面板菜单）----
  {
    const auto& tray = TrayHost::MenuLabels();
    Check(L"A24 入口①：托盘 6 项含「设置」",
          std::find(tray.begin(), tray.end(), L"设置") != tray.end());
    const auto& panel = FolderWindow::PanelMenuLabels();
    Check(L"A24 入口②：面板 8 项含「设置」",
          std::find(panel.begin(), panel.end(), L"设置") != panel.end());

    FolderWindow w;
    const bool c = w.Create(GetModuleHandleW(nullptr), 420, 320);
    Check(L"A24 入口③前置：挂件窗口创建", c);
    if (c) {
      // 入口② 的下半跳：菜单项「设置」必须**真的被派发**到调用方钩子（不是只有标签）。
      //   补这条的原因（2026-10-21 收尾轮）：原断言只查"7 项里有设置"，
      //   InvokePanelMenuItem 的 case 若漏掉 kPanelMenuSettings，夹具仍会全绿。
      int dispatched = -2;
      w.SetPanelMenuHook([&dispatched](int id) { dispatched = id; });
      Check(L"A24 入口②：面板「设置」真的派发到钩子",
            w.InvokePanelMenuItem(FolderWindow::kPanelMenuSettings) &&
                dispatched == FolderWindow::kPanelMenuSettings,
            L"id=" + std::to_wstring(dispatched));
      // 反向：未被本窗口接受的 id 不得冒充设置（防止"任何 id 都回落到设置"）
      dispatched = -2;
      Check(L"A24 入口②：未接受的 id 不会冒充「设置」",
            !w.InvokePanelMenuItem(999) && dispatched == -2,
            L"id=" + std::to_wstring(dispatched));
      w.SetPanelMenuHook(nullptr);

      w.SetGrid(GridSpec{3, 3});
      w.SetExpanded(false);
      w.RelayoutAndRedraw();
      const RECT ir = w.rect();
      const POINT iconPt{(ir.left + ir.right) / 2, (ir.top + ir.bottom) / 2};
      int cell = -1;
      Check(L"A24 入口③：收起态图标右键 → 面板菜单（与面板同源）",
            w.MenuKindForPoint(iconPt, &cell) == FolderWindow::MenuKind::Panel);
      Check(L"A24 窗口外右键 → 无菜单",
            w.MenuKindForPoint(POINT{ir.right + 200, ir.bottom + 200}) ==
                FolderWindow::MenuKind::None);

      // 展开态：格 → 条目菜单；空白 → 面板菜单（要先有条目，否则面板里全是空白）
      {
        std::vector<FolderWindow::Item> items;
        for (int i = 0; i < 4; ++i) {
          FolderWindow::Item it;
          it.name = L"item" + std::to_wstring(i);
          it.entryPath = L"C:////Windows////System32////notepad.exe";
          items.push_back(std::move(it));
        }
        w.SetItems(std::move(items));
        w.RelayoutAndRedraw();
      }
      w.SetExpanded(true);
      // G3：不能用固定 800 次——DComp 模式无 DwmFlush，空转 tick ~0.2ms，800 次只走过
      //   ~160ms 墙钟，动画（500ms）跑不完 ⇒ animating 恒真、命中前置必失败（实测）。
      //   改为"大次数 + 墙钟兜底"，两种呈现路径下语义一致。
      for (int guard = 0; guard < 20000 && w.animating(); ++guard) {
        w.TickAnimation();
        if (guard % 256 == 255) Sleep(1);   // 让真实时间流逝（DComp 无 flush，tick 极快）
      }
      POINT cellPt{};
      const bool hasCell = FindCellPoint(&w, &cellPt);
      Check(L"A24 展开态存在可命中的条目格（前置）", hasCell,
            L"animating=" + std::to_wstring(w.animating() ? 1 : 0) +
                L" frames=" + std::to_wstring(w.frameSampleCount()) +
                L" rect=" + std::to_wstring(w.rect().right - w.rect().left) +
                L"x" + std::to_wstring(w.rect().bottom - w.rect().top));
      if (hasCell) {
        Check(L"A24 展开态：格上右键 → 条目菜单",
              w.MenuKindForPoint(cellPt) == FolderWindow::MenuKind::Item);
      }
      w.Destroy();
    }
  }

  {
    win.ShowAt(anchor, work, 96);
    SendMessageW(win.hwnd(), WM_ACTIVATE, WA_ACTIVE, 0);
    SendMessageW(win.hwnd(), WM_ACTIVATE, WA_INACTIVE, 0);
    Check(L"REV-06 刚显示时短暂失焦保持可见", win.visible());
    Sleep(200);
    SendMessageW(win.hwnd(), WM_ACTIVATE, WA_INACTIVE, 0);
    Check(L"REV-06 保护期后失焦关闭", !win.visible());
  }

  // ---- 设置窗口可拖动移动 + 滑块拖动实时预览不落盘 ----
  {
    win.ShowAt(anchor, work, 96);
    RECT before{};
    GetWindowRect(win.hwnd(), &before);
    // 顶部标题栏区拖动（客户坐标 (40, 22)）
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 22));
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(100, 62));
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(100, 62));
    RECT after{};
    GetWindowRect(win.hwnd(), &after);
    Check(L"设置窗口标题区拖动可移动窗口位置",
          after.left > before.left + 20 && after.top > before.top + 15,
          L"dx=" + std::to_wstring(after.left - before.left) +
              L" dy=" + std::to_wstring(after.top - before.top));

    const int beforeChg = changed;
    const int beforePrev = previewed;
    const RECT sr = win.rowRectForTest(SettingsWindow::kRowOpacity);
    const int sy = (sr.top + sr.bottom) / 2;
    const int sx1 = sr.right - 120;
    const int sx2 = sr.right - 30;
    SendMessageW(win.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(sx1, sy));
    SendMessageW(win.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(sx2, sy));
    const bool livePreviewNoSave = (previewed > beforePrev) && (changed == beforeChg);
    SendMessageW(win.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(sx2, sy));
    Check(L"滑块拖动期间触发实时预览（不落盘），松手后落盘一次",
          livePreviewNoSave && changed == beforeChg + 1,
          L"preview=" + std::to_wstring(previewed - beforePrev) +
              L" save=" + std::to_wstring(changed - beforeChg));
  }

  // ---- 键盘：Esc 关闭 ----
  {
    win.ShowAt(anchor, work, 96);
    const bool visibleBefore = win.visible();
    const bool handled = win.HandleKeyDown(VK_ESCAPE);
    Check(L"A24 Esc 关闭面板", visibleBefore && handled && !win.visible());
  }

  g_table += L"\n# 汇总: checks=" + std::to_wstring(g_checks) + L" fail=" +
             std::to_wstring(g_bad) + L"\n";
  WriteReport(dir, L"B6b-test-settings.md", g_table);
  win.Destroy();
  Log::Info(L"test-settings 结束: checks=" + std::to_wstring(g_checks) + L" fail=" +
            std::to_wstring(g_bad));
  return g_bad == 0 ? 0 : 2;
}

}  // namespace mf
