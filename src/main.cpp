// MacFolder · src/main.cpp
// B1 入口：
//   ① 解析命令行（--probe-* 走探针，跑完即退；否则进托盘常驻）
//   ② 初始化日志 / DPI / 单实例 / 配置 / 托盘 / 挂件窗口
//   ③ 消息循环
//
// 探针全部是「程序内 API 驱动」，不注入真实键鼠（设计-v4 附录 C）。

#include <windows.h>

#include <objbase.h>   // CoInitializeEx / CoUninitialize（COM 单元）
#include <shellapi.h>

#include <string>

#include "app/SingleInstance.h"
#include "app/TrayHost.h"
#include "common/CmdLine.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/Probes.h"
#include "shell/IconService.h"
#include "ui/FolderWindow.h"

#pragma comment(lib, "shell32.lib")

constexpr UINT WM_TRAY = WM_APP + 1;

mf::FolderWindow* g_widget = nullptr;
mf::TrayHost* g_tray = nullptr;
bool g_running = true;

std::wstring LogDirForApp() {
  // 日志与配置同根（%APPDATA%\MacFolder\），便于排障时对齐
  return mf::ConfigStore::DefaultRoot();
}

void HandleTrayCommand(UINT cmd) {
  switch (cmd) {
    case mf::TrayHost::kMenuExit:
      mf::Log::Info(L"托盘: 退出");
      g_running = false;
      PostQuitMessage(0);
      break;
    case mf::TrayHost::kMenuShowAll:
    case mf::TrayHost::kMenuHideAll:
      mf::Log::Info(L"托盘: 显示/隐藏（B1 占位，多文件夹管理归 B6）");
      break;
    default:
      break;
  }
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TRAY: {
      if (LOWORD(lp) == WM_RBUTTONUP && g_tray) {
        POINT pt{};
        GetCursorPos(&pt);   // 读光标位置不算注入输入（附录 C 禁的是 SendInput 一类）
        g_tray->ShowMenu(pt, HandleTrayCommand);
      }
      return 0;
    }
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

int RunApp(bool trialMode = false, const std::wstring& labelArg = L"",
           bool hasLabelArg = false, bool animOff = false,
           const std::wstring& expandDir = L"") {
  HINSTANCE hInst = GetModuleHandleW(nullptr);

  // 单实例：第二个实例把指令转给首实例后自己退出
  if (mf::SingleInstance::Acquire() == mf::SingleInstance::Role::Secondary) {
    mf::Log::Info(L"已是运行中的实例 → 转发指令并退出");
    mf::SingleInstance::SendToPrimary(L"show");
    return 0;
  }

  // 配置（B1：只有 positions 最小配置）
  mf::ConfigStore store;
  std::wstring err;
  // ⚠ B1 复检（2026-10-12）：Load 失败时**不得**在退出时把默认配置写回去 ——
  //   否则"配置文件读取失败（占用/权限/超限/损坏）"会被一次 Save 变成"用户配置被默认值覆盖"。
  //   只有在确认文件不存在（首次运行）或解析确认成功时才允许落盘。
  bool allowSave = true;
  if (!store.Load(&err)) {
    mf::Log::Error(L"配置载入失败，用默认继续（**本次不落盘**，避免覆盖原配置）: " + err);
    store = mf::ConfigStore{};
    allowSave = false;
  }

  // 挂件窗口（先创建，再恢复到存档位置）
  // B1 实测教训：RestorePosition 内部依赖 hwnd_，必须在 Create 之后调用；
  //   之前把它放在 Create 之前，导致"恢复位置"整条路径静默失效（且退出时存成 0,0）。
  mf::FolderWindow widget;
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  int x = work.left + 200;
  int y = work.top + 200;
  if (!widget.Create(hInst, x, y)) {
    mf::Log::Error(L"挂件窗口创建失败");
    return 1;
  }
  if (!store.cfg.positions.empty()) {
    widget.RestorePosition(store);
  }
  g_widget = &widget;

  // ---- 动画开关（2026-10-15 口径变更）----
  // 默认**自己播动画**，与 Windows「动画效果」总开关**解耦**
  //   （见 ui/Animator.cpp `animationsEnabled()` 的长注释：本动画完全自研，不依赖系统动画设施）。
  //   · 默认：播放。
  //   · `--no-anim`：显式关闭（无障碍偏好：嫌晃眼的人用这个，而不是被系统设置隐式决定）。
  //   · `--force-anim`：兼容保留（与默认等价，老命令/脚本不失效）。
  if (animOff) {
    widget.SetForceAnimations(false);
    mf::Log::Info(L"RunApp: --no-anim 生效（显式关闭展开/收起动画）");
  }

  // ---- 展开方向（2026-10-15 新增 CLI；默认已改为 Right，见 D28）----
  //   `--expand=down` / `--expand=right`：运行期覆盖，便于对照两种落位。
  //   ⚠ 只支持 down/right 两向（LayoutEngine 的能力边界）；其它值**明确报错并保持默认**，
  //     不静默忽略（否则用户以为设生效了、实际没变）。
  if (!expandDir.empty()) {
    if (expandDir == L"down") {
      widget.SetExpandDir(mf::ExpandDir::Down);
      mf::Log::Info(L"RunApp: --expand=down 生效（面板在块下方）");
    } else if (expandDir == L"right") {
      widget.SetExpandDir(mf::ExpandDir::Right);
      mf::Log::Info(L"RunApp: --expand=right 生效（面板在块右侧）");
    } else {
      mf::Log::Error(L"RunApp: --expand 取值无效（只支持 down|right），保持默认 Right: " + expandDir);
    }
  }

  // B4 切片 3：给挂件喂**真实条目 + 真实图标**（B6 之后改读配置；现在先让挂件有内容可动）。
  //   图标解析走产品自己的 IconService —— 按当前 DPI 传 dim（KI-070：不传会在 200% 下模糊）。
  {
    using mf::FolderWindow;
    mf::IconService icons(mf::ConfigStore::DefaultRoot() + L"\\icons");
    UINT dpi = mf::DpiForWindow(widget.hwnd());
    const int dim = mf::DipToPx(48, dpi) * 2;   // 48 DIP 显示尺寸 ×2 取图（抗缩放）
    widget.SetIconResolver([&icons, dim](const std::wstring& path) -> std::wstring {
      mf::IconResult r = icons.GetPng(path, dim);
      return r.ok ? r.pngPath : std::wstring();
    });

    std::vector<FolderWindow::Item> items;
    struct Src { const wchar_t* name; const wchar_t* path; };
    const Src srcs[] = {
        {L"记事本",     L"C:\\Windows\\System32\\notepad.exe"},
        {L"命令提示符", L"C:\\Windows\\System32\\cmd.exe"},
        {L"字符映射表", L"C:\\Windows\\System32\\charmap.exe"},
        {L"注册表编辑器", L"C:\\Windows\\regedit.exe"},
        {L"Windows 目录", L"C:\\Windows"},
        {L"用户目录",   L"C:\\Users"},
        {L"资源管理器", L"C:\\Windows\\explorer.exe"},
        {L"DirectX 诊断", L"C:\\Windows\\System32\\dxdiag.exe"},
        {L"坏条目（不存在）", L"C:\\no\\such\\target.exe"},   // A7：失效条目
    };
    for (const auto& s : srcs) {
      FolderWindow::Item it;
      it.name = s.name;
      it.entryPath = s.path;
      it.missing = (std::wstring(s.path).find(L"\\no\\such\\") != std::wstring::npos);
      items.push_back(it);
    }
    widget.SetItems(std::move(items));
    widget.SetGrid(mf::GridSpec{3, 3});
    // B4k（D23）：收起态标签 —— 配置 label 字段（默认「文件夹」）；--label=xxx 一键改名并落盘。
    //   改名为什么写盘：用户用 --label 就是要持久改名，"改了但重启就丢"等于没改；
    //   仅当显式传了 --label 才写（普通启动不落盘，维持 B1 的"启动不写配置"纪律）。
    if (hasLabelArg) {
      widget.SetLabel(labelArg);
      store.cfg.label = labelArg;
      if (allowSave) {
        if (!store.SaveAtomic(&err)) mf::Log::Error(L"label 落盘失败: " + err);
      }
      mf::Log::Info(L"--label 已生效并落盘: \"" + labelArg + L"\"");
    } else {
      widget.SetLabel(store.cfg.label);
    }
    widget.RelayoutAndRedraw();

    // --trial（B4 停等点试用模式）：**默认展开**，并把操作说明写进日志/stdout。
    //   刻意做成开关而不是改默认行为：设计 §3 的常态是"收起"，常驻语义不能被试用改掉。
    if (trialMode) {
      widget.SetExpanded(true);
      mf::Log::Info(L"—— B4 试用模式 ——");
      mf::Log::Info(L"· 单击图标块：展开 / 收起（300ms 动画）");
      mf::Log::Info(L"· Esc：收起");
      mf::Log::Info(L"· 1-9：启动当前页第 N 项（日志可见，真启动归 B5）");
      mf::Log::Info(L"· PageUp / PageDown 或 ← / →：翻页");
      mf::Log::Info(L"· Enter：启动聚焦项");
      mf::Log::Info(L"· 托盘右键 → 退出；日志在 %APPDATA%\\MacFolder\\MacFolder-*.log");
    }
  }

  // 托盘（用一个隐藏消息窗口承载回调）
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = TrayWndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"MacFolder.TrayHost";
  RegisterClassExW(&wc);
  HWND trayWnd = CreateWindowExW(0, L"MacFolder.TrayHost", L"MacFolder", 0, 0, 0, 0, 0,
                                 nullptr, nullptr, hInst, nullptr);

  mf::TrayHost tray;
  tray.Create(trayWnd, WM_TRAY, nullptr, L"MacFolder 程序文件夹");
  g_tray = &tray;

  mf::SingleInstance::StartServer([](std::wstring cmd) {
    mf::Log::Info(L"收到管道指令: " + cmd);
    // B1 只记录；"show"/"hide" 的具体行为归 B6（多文件夹管理）
  });

  mf::Log::Info(L"MacFolder 已启动（B1 骨架），进入消息循环");
  MSG msg{};
  while (g_running && GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  // 退出前落盘位置
  if (allowSave) {
    widget.SavePosition(&store);
    if (!store.SaveAtomic(&err)) {
      mf::Log::Error(L"位置落盘失败: " + err);
    }
  } else {
    mf::Log::Warn(L"配置未能载入 → 跳过本次落盘（保护原文件不被默认值覆盖）");
  }
  // ⚠ 必须在返回前停掉并 join 管道线程：
  //   B1 复检实测 —— 此前没有这一步，进程"正常关闭"实际以 0xC0000409 (STATUS_STACK_BUFFER_OVERRUN,
  //   即 std::terminate 的 abort) 结束，而 b1-selftest 只看"进程是否退出"、从不看退出码，所以没被发现。
  mf::SingleInstance::StopServer();
  tray.Remove();
  widget.Destroy();
  mf::Log::Info(L"MacFolder 退出");
  return 0;
}

namespace {

// COM 单元初始化（RAII）。
// ⚠ B1 复检补做截图时实测发现：本项目**从未**做过 CoInitialize —— 设计-v4 §5.1 只把
//   CoInitializeEx 写在"Worker 线程池(图标提取)"名下，主线程一直没做。
//   症状：`CoCreateInstance(WICImagingFactory)` 返回 **0x800401F0 (CO_E_NOTINITIALIZED)**。
//   更麻烦的是它**时好时坏**（WIC 工厂有时能建成功）—— 这种"偶发失败"最容易在
//   B2′（IShellLink / IShellItemImageFactory）和 B4（D2D/DComp）里变成难查的随机故障。
//   故：主线程统一 STA 初始化，退出时反初始化。
struct ComScope {
  HRESULT hr = E_FAIL;
  bool owned = false;
  ComScope() {
    hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // RPC_E_CHANGED_MODE：本线程已是别的套间模型（不该发生），不算失败，也不由我们反初始化
    owned = SUCCEEDED(hr);
  }
  ~ComScope() {
    if (owned) CoUninitialize();
  }
};

}  // namespace

int wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int) {
  mf::LogConfig lc;
  lc.alsoStdout = true;
  lc.dir = LogDirForApp();
  mf::Log::Init(lc);

  // COM 必须在任何 WIC/Shell/D2D 调用之前初始化（见上面 ComScope 的说明）
  ComScope com;
  if (FAILED(com.hr)) {
    mf::Log::Error(std::wstring(L"CoInitializeEx 失败（COM 不可用，WIC/Shell 相关功能会失败）: ") +
                   mf::HrText(com.hr));
  }

  mf::CmdLine cl = mf::CmdLine::Parse(lpCmdLine ? lpCmdLine : L"");
  const bool trialMode = cl.Has(L"trial");

  // DPI 感知必须在创建任何窗口之前（设计-v4 §5.1）
  mf::EnablePerMonitorDpiAwareness();

  int rc = 0;
  if (cl.Has(L"probe-desktop-layer")) {
    rc = mf::RunProbeDesktopLayer();
  } else if (cl.Has(L"probe-duplication")) {
    rc = mf::RunProbeDuplication();
  } else if (cl.Has(L"probe-dwm-backdrop")) {
    rc = mf::RunProbeDwmBackdrop();
  } else if (cl.Has(L"probe-glass-chain")) {
    rc = mf::RunProbeGlassChain();
  } else if (cl.Has(L"probe-shots")) {
    rc = mf::RunProbeShots(cl.Get(L"probe-shots"));
  } else if (cl.Has(L"probe-icons")) {
    rc = mf::RunProbeIcons(cl.Get(L"probe-icons", L"icons-out"));
  } else if (cl.Has(L"probe-shortcuts")) {
    rc = mf::RunProbeShortcuts(cl.Get(L"probe-shortcuts", L"shortcuts-out"));
  } else if (cl.Has(L"test-launch")) {
    int n = 100;
    std::wstring v = cl.Get(L"test-launch");
    if (!v.empty()) n = _wtoi(v.c_str());
    rc = mf::RunTestLaunch(n);
  } else if (cl.Has(L"test-layout")) {
    rc = mf::RunTestLayout(cl.Get(L"test-layout", L"layout-out"), cl.Has(L"test-layout-break"));
  } else if (cl.Has(L"test-render")) {
    rc = mf::RunTestRender(cl.Get(L"test-render", L"render-out"), cl.Has(L"test-render-break"));
  } else if (cl.Has(L"test-widget")) {
    rc = mf::RunTestWidget(cl.Get(L"test-widget", L"widget-out"));
  } else if (cl.Has(L"help")) {
    mf::Log::Info(L"MacFolder 探针/测试开关（B1 + B2′）：");
    mf::Log::Info(L"  --probe-desktop-layer   桌面层 Z 序实验（A 组机器可判 / B 组人工）+ 共存进程记录");
    mf::Log::Info(L"  --probe-duplication     DXGI 桌面复制 + WDA 自反馈 A/B 对照");
    mf::Log::Info(L"  --probe-dwm-backdrop    DWM backdrop 在桌面层是否生效（A/B 对照）");
    mf::Log::Info(L"  --probe-glass-chain     D2D 效果链三尺寸计时");
    mf::Log::Info(L"  --probe-shots=<目录>     产出验收截图（收起态/被覆盖/托盘）");
    mf::Log::Info(L"  --probe-icons=<目录>     20 异构条目图标导出 + 解析耗时表（B2′）");
    mf::Log::Info(L"  --probe-shortcuts=<目录>  .lnk 解析表（B2′）");
    mf::Log::Info(L"  --test-launch=<次数>     程序内 API 启动 N 次 + 残留核对（B2′）");
    mf::Log::Info(L"  --test-layout=<目录>     几何/分页/DPI/边缘避让判定表（B4）；退出码 0=全过 2=有 FAIL");
    mf::Log::Info(L"  --test-layout-break     与上者同跑，但**故意把期望值改错**（门禁 0：证明判定表会红）");
    mf::Log::Info(L"  --test-render=<目录>     渲染器像素自证：五状态落 PNG + 圆角/图标/文字/徽标断言（B4）");
    mf::Log::Info(L"  --test-render-break     与上者同跑，但故意反向圆角期望（门禁 0：证明渲染断言会红）");
    mf::Log::Info(L"  --test-widget=<目录>     真窗口集成自证：收起/展开/命中表四态/零重绘/翻页收窄（B4）");
    mf::Log::Info(L"  --trial                 B4 停等点试用模式：默认展开 + 打印操作说明");
    mf::Log::Info(L"  --label=<名字>           B4k：设置收起态底部标签并持久化（空 = 隐藏标签）");
    mf::Log::Info(L"  --no-anim               显式关闭展开/收起动画（**默认是播放**，与系统「动画效果」无关）");
    mf::Log::Info(L"  --expand=down|right     展开方向（**默认 right**；只支持这两向）");
    mf::Log::Info(L"  --version               版本信息");
  } else if (cl.Has(L"version")) {
    mf::Log::Info(L"MacFolder B1 (schema 2 minimal) build 0.1.0");
  } else {
    // B4k：--label 由 wWinMain 解析后传入（RunApp 拿不到 cl）
    rc = RunApp(trialMode, cl.Get(L"label", L""), cl.Has(L"label"), cl.Has(L"no-anim"),
                cl.Get(L"expand", L""));
  }

  mf::Log::Shutdown();
  return rc;
}
