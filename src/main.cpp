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
#include "shell/LaunchService.h"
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
           bool hasLabelArg = false, bool animOff = false) {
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

  // （2026-10-15 D29：原 `--expand=down|right` 已删除 —— 面板不再"朝某一侧展开"，
  //   改为**以块中心为中心对称放大**，方向概念整体作废。）

  // B4 切片 3 + **B5**：给挂件喂条目与图标。
  //   B5 起数据源 = 配置的 items[]；配置里**没有** items 时才用内置的演示条目（B1/B4 沿用）。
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

    // ---- B5：条目来源 ----
    const std::wstring ownedRoot = FolderWindow::DefaultOwnedRoot(store.cfg.id);
    std::vector<mf::b5::Item> model;
    if (store.cfg.hasItems) {
      model = mf::b5::FromConfig(store.cfg, ownedRoot);
      mf::Log::Info(L"B5: 条目来自配置（" + std::to_wstring(model.size()) + L" 项）");
    } else {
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
        mf::b5::Item it;
        it.path = s.path;
        it.sourcePath = s.path;
        it.display = s.name;
        model.push_back(std::move(it));
      }
      mf::Log::Info(L"B5: 配置里没有 items，使用内置演示条目（" + std::to_wstring(model.size()) + L" 项）");
    }
    widget.SetModel(std::move(model), ownedRoot);

    // ---- B5：落盘钩子（**每一条写动作的唯一出口**，见 FolderWindowB5.cpp 纪律①）----
    //   为什么在这里弯一层：FolderWindow 不该认识 ConfigStore；配置写盘的所有权留在 main。
    //   ⚠ 顺序要紧：它必须在 `--label` 那次 SaveAtomic **之前**装好。否则 label 落盘时
    //     store.cfg.items 还是空的（hasItems=false），一旦被写成 items:[]，
    //     用户面板上的条目就会在下次启动时整体消失（B5 的"未配置 ≠ 空配置"防的就是这个）。
    widget.SetPersistHook([&store, &err](const std::vector<mf::b5::Item>& items) {
      mf::b5::ToConfig(items, &store.cfg);
      if (!store.SaveAtomic(&err)) mf::Log::Error(L"B5 条目落盘失败: " + err);
    });
    if (store.cfg.hasItems) {
      // 配置里本来就有条目 ⇒ 先把 canonical 形态（order 已规范化）同步给 store，
      // 这样即便本次运行**不做任何操作**，只会写位置/标签的 Save 也不会把条目表丢掉。
      mf::b5::ToConfig(widget.model(), &store.cfg);
    }


    // ---- B5：注册 OLE 拖放（必须在窗口已创建、且线程是 STA 之后）----
    {
      std::wstring derr;
      if (!widget.RegisterDropTarget(&derr)) {
        mf::Log::Error(L"B5: 拖放注册失败（拖入/拖出不可用）: " + derr);
      }
    }

    // ---- B5：启动钩子（键盘 1-9 / Enter / 菜单"以管理员运行"共用）----
    //   走 B2′ 的 LaunchService（ShellExecuteEx + 失败文案），不注入输入（附录 C）。
    widget.SetLaunchHook([](const mf::b5::Item& it, bool admin) {
      const mf::LaunchResult r = mf::LaunchService::Launch(it.path, L"", L"", admin);
      if (!r.ok) mf::Log::Error(L"启动失败: " + it.path + L"  " + r.failureHint);
      return r.ok;
    });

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
      mf::Log::Info(L"—— 试用模式（B4 + B5）——");
      mf::Log::Info(L"· 单击图标块：展开 / 收起（展开 500ms 动画，D30 后）");
      mf::Log::Info(L"· 把文件/快捷方式从桌面拖到面板或图标上：加入并落盘（.exe 不复制实体）");
      mf::Log::Info(L"· 面板内按住条目拖到别处：排序（松手即落盘）");
      mf::Log::Info(L"· 把条目从面板拖出去：复制到桌面/资源管理器（系统文件只允许复制）");
      mf::Log::Info(L"· 右键条目：重命名 / 移除引用 / 打开所在目录 / 复制路径 / 以管理员运行 / 属性");
      mf::Log::Info(L"· Ctrl+Z：撤销上一步（排序 / 重命名 / 移除引用 / 拖出）");
      mf::Log::Info(L"· Esc：收起；PageUp/PageDown 或 ←/→：翻页；1-9 / Enter：启动条目");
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
//
// ⚠⚠ B5（2026-10-17）实测移除 `COINIT_DISABLE_OLE1DDE`：
//   `--test-drop` 首次跑时 `RegisterDragDrop` 返回 **0x8007000E (E_OUTOFMEMORY)**，而进程刚启动、
//   内存充足 —— 这个错误码在这里的真实含义是"OLE 拖放设施没有初始化"。
//   **拖放（IDropTarget/IDataObject/DoDragDrop）依赖 OLE1 DDE 那套设施**，把它关掉就等于
//   把 B5 的整条拖放路径关掉（注册失败 → 用户拖不进也拖不出）。
//   现在只保留 APARTMENTTHREADED（拖放要求的单线程套间），不再禁用 OLE1DDE。
struct ComScope {
  HRESULT hr = E_FAIL;
  bool owned = false;
  ComScope() {
    hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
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
  } else if (cl.Has(L"test-drop")) {
    rc = mf::RunTestDrop(cl.Get(L"test-drop", L"drop-out"), cl.Has(L"test-drop-break"));
  } else if (cl.Has(L"test-drop-break")) {
    // 只给 break：同目录，且**故意把关卡弄红**（门禁 0 的"这套夹具真的会红吗"证明）
    rc = mf::RunTestDrop(cl.Get(L"test-drop-break", L"drop-break-out"), true);
  } else if (cl.Has(L"test-undo")) {
    rc = mf::RunTestUndo(cl.Get(L"test-undo", L"undo-out"), cl.Has(L"test-undo-break"));
  } else if (cl.Has(L"test-undo-break")) {
    rc = mf::RunTestUndo(cl.Get(L"test-undo-break", L"undo-break-out"), true);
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
    mf::Log::Info(L"  --version               版本信息");
  } else if (cl.Has(L"version")) {
    mf::Log::Info(L"MacFolder B1 (schema 2 minimal) build 0.1.0");
  } else {
    // B4k：--label 由 wWinMain 解析后传入（RunApp 拿不到 cl）
    rc = RunApp(trialMode, cl.Get(L"label", L""), cl.Has(L"label"), cl.Has(L"no-anim"));
  }

  mf::Log::Shutdown();
  return rc;
}
