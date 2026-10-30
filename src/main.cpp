// MacFolder · src/main.cpp
// 入口：
//   ① 解析命令行（--probe-* / --test-* 走探针，跑完即退；否则进托盘常驻）
//   ② 初始化日志 / DPI / 单实例 / 配置 / 多文件夹挂件 / 托盘 / 热键 / 自启
//   ③ 消息循环
//
// **B6（2026-10-21）**：从"单文件夹 + 托盘两项"变成
//   · 多文件夹（`folders[]` 每个一条 FolderWindow，位置/条目各自落盘）
//   · 托盘 6 项（显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 关于 / 退出）
//   · 命名管道指令真正落地（show/hide/toggle/newfolder/settings/about/quit）
//   · F1 全局热键（RegisterHotKey，**不是钩子**；冲突时提示改键，不静默失败）
//   · 开机自启（HKCU Run，默认关；只有 settings.autostart=true 才写）
//   · 面板右键 7 项里的"新建程序文件夹 / 重命名 / 排序方式 / 打开数据文件夹 / 设置 / 退出"
//
// 探针全部是「程序内 API 驱动」，不注入真实键鼠（设计-v6 附录 C）。

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>

#include <memory>
#include <string>
#include <vector>

#include "app/Autostart.h"
#include "app/CrashHandler.h"
#include "app/SingleInstance.h"
#include "app/TrayHost.h"
#include "capture/CaptureService.h"
#include "common/CmdLine.h"
#include "common/Com.h"
#include "common/Dpi.h"
#include "common/Hotkey.h"
#include "common/Log.h"
#include "common/Util.h"
#include "config/ConfigStore.h"
#include "probe/Probes.h"
#include "probe/ShotCapture.h"
#include "shell/IconService.h"
#include "shell/LaunchService.h"
#include "ui/FolderWindow.h"
#include "ui/LayoutEngine.h"
#include "ui/SettingsWindow.h"

#pragma comment(lib, "shell32.lib")

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
// 管道线程/其它窗口 → UI 线程的指令投递（**不要**在工作线程里直接碰 UI）
constexpr UINT WM_APP_CMD = WM_APP + 12;

// 管道指令（与 SingleInstance 的文本协议一一对应）
enum class AppCmd : int {
  None = 0,
  Show,
  Hide,
  Toggle,
  NewFolder,
  Settings,
  About,
  Quit,
};

// 进程级状态：托盘窗口过程是静态函数，需要一个稳定的入口。
struct AppState {
  mf::ConfigStore store;
  bool allowSave = true;
  std::vector<std::unique_ptr<mf::FolderWindow>> widgets;   // 与 store.cfg.folders **同序**
  std::unique_ptr<mf::IconService> icons;
  mf::TrayHost tray;
  HWND trayWnd = nullptr;
  bool hotkeyRegistered = false;
  bool trialMode = false;
  // KI-269（2026-10-30）：配置载入失败（损坏/超限/被锁）—— 此时 `allowSave=false`，
  //   用户改的位置与设置**全部不会保存**。修前只有一行 Error 日志，用户只会觉得
  //   "每次重启位置都变"，不知道自己处在只读降级态。托盘建好后弹一次气泡告知。
  bool configBroken = false;
  // B6b：设置面板（懒创建：三个入口共用一个窗口）
  std::unique_ptr<mf::SettingsWindow> settings;
  size_t settingsAnchor = 0;   // 以哪个挂件的锚点定位（最近一次打开它的那个）
  std::unique_ptr<mf::CaptureService> capture;   // B7a-2：抓帧服务（B7a-1 交付本体）
};

AppState* g_app = nullptr;

// 前向声明（CreateWidget 的菜单钩子会用到；定义在下方）
void ShowSettings(AppState* app, size_t anchorIndex);
void ApplySettingsChange(AppState* app, const std::wstring& what);

std::wstring LogDirForApp() {
  // 日志与配置同根（%APPDATA%\MacFolder\），便于排障时对齐
  return mf::ConfigStore::DefaultRoot();
}

// 2026-10-30（KI-265）：夹具/诊断调用的日志目录。
//   为什么必须与产品分开：产品实例用 `_SH_DENYWR` 占着当日日志文件，任何并发的夹具都打不开，
//   于是回落到 `-p<pid>.log`；跑几百次门禁就在用户 %APPDATA% 里留下几百个文件
//   （实测 758 个 .log / 180MB，而 icons 只有 972KB）。夹具日志改写到 %TEMP%，随系统清理。
std::wstring FixtureLogDir() {
  wchar_t buf[MAX_PATH]{};
  const DWORD n = GetTempPathW(MAX_PATH, buf);
  if (n == 0) return LogDirForApp();
  std::wstring d(buf);
  while (!d.empty() && d.back() == L'\\') d.pop_back();
  return d + L"\\MacFolder-logs";
}

mf::FolderConfig* FolderAt(AppState* app, size_t i) {
  if (!app || i >= app->store.cfg.folders.size()) return nullptr;
  return &app->store.cfg.folders[i];
}

bool Persist(AppState* app, const wchar_t* why) {
  if (!app) return false;
  if (!app->allowSave) {
    mf::Log::Warn(std::wstring(L"配置未载入 → 跳过落盘（保护原文件）: ") + why);
    return false;
  }
  std::wstring err;
  if (!app->store.SaveAtomic(&err)) {
    mf::Log::Error(std::wstring(L"落盘失败(") + why + L"): " + err);
    return false;
  }
  return true;
}

AppCmd ParseAppCmd(const std::wstring& raw) {
  std::wstring s;
  for (wchar_t c : raw) {
    if (c == L'\0') break;   // 管道按字节收，尾部可能有填充
    s.push_back((wchar_t)towlower(c));
  }
  // 去空白
  const size_t b = s.find_first_not_of(L" \t\r\n");
  if (b == std::wstring::npos) return AppCmd::None;
  const size_t e = s.find_last_not_of(L" \t\r\n");
  s = s.substr(b, e - b + 1);

  if (s == L"show") return AppCmd::Show;
  if (s == L"hide") return AppCmd::Hide;
  if (s == L"toggle") return AppCmd::Toggle;
  if (s == L"newfolder" || s == L"new-folder") return AppCmd::NewFolder;
  if (s == L"settings") return AppCmd::Settings;
  if (s == L"about") return AppCmd::About;
  if (s == L"quit" || s == L"exit") return AppCmd::Quit;
  return AppCmd::None;
}

void SetAllVisible(AppState* app, bool show) {
  if (!app) return;
  for (auto& w : app->widgets) {
    if (!w) continue;
    // 收起态窗口 = 桌面上的图标块；隐藏 = 整个窗口不显示（不是"收起"）
    ShowWindow(w->hwnd(), show ? SW_SHOWNOACTIVATE : SW_HIDE);
    mf::Log::Info(std::wstring(L"显示/隐藏: ") + (show ? L"显示" : L"隐藏") + L" 一个挂件窗口");
  }
}

bool AnyVisible(AppState* app) {
  if (!app) return false;
  for (auto& w : app->widgets) {
    if (w && IsWindowVisible(w->hwnd())) return true;
  }
  return false;
}

void ShowAbout(HWND owner) {
  const std::wstring text =
      L"MacFolder 程序文件夹\n"
      L"版本 0.1.0（B6 构建）\n\n"
      L"许可证：MIT（全文见安装目录 LICENSE）\n"
      L"第三方依赖：产品端零依赖；third_party/liquid-glass 仅用于设计样板，\n"
      L"不参与编译、不随产品分发。\n\n"
      L"数据目录：%APPDATA%\\MacFolder\\\n"
      L"权利主体：MacFolder <macfolder@local>";
  MessageBoxW(owner, text.c_str(), L"关于 MacFolder", MB_OK | MB_ICONINFORMATION);
}

void OpenDataDir(HWND owner) {
  const std::wstring dir = mf::ConfigStore::DefaultRoot();
  // 目录可能还不存在（首次运行且未落盘）：先建
  SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
  SHELLEXECUTEINFOW ei{};
  ei.cbSize = sizeof(ei);
  ei.fMask = SEE_MASK_FLAG_NO_UI;
  ei.lpVerb = L"open";
  ei.lpFile = dir.c_str();
  ei.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&ei)) {
    mf::Log::Error(L"打开数据文件夹失败: " + mf::LastErrorText() + L"  " + dir);
    MessageBoxW(owner, (L"打不开数据文件夹：\n" + dir).c_str(), L"MacFolder", MB_OK | MB_ICONWARNING);
  } else {
    mf::Log::Info(L"已打开数据文件夹: " + dir);
  }
}

// ---- 重命名文件夹：自绘不了输入框，用最小的模态窗口（EDIT + 确定/取消）----
struct PromptState {
  std::wstring text;
  bool done = false;
  bool ok = false;
  HWND edit = nullptr;
};

LRESULT CALLBACK PromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  auto* st = reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_NCCREATE: {
      auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
      return TRUE;
    }
    case WM_CREATE: {
      st = reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      if (!st) return -1;
      const HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
      st->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->text.c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 14, 14, 320,
                                 26, hwnd, (HMENU)100, nullptr, nullptr);
      SendMessageW(st->edit, WM_SETFONT, (WPARAM)font, TRUE);
      SendMessageW(st->edit, EM_SETSEL, 0, -1);
      HWND okBtn = CreateWindowExW(0, L"BUTTON", L"确定",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 190, 52,
                                   70, 26, hwnd, (HMENU)IDOK, nullptr, nullptr);
      HWND cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                       266, 52, 70, 26, hwnd, (HMENU)IDCANCEL, nullptr, nullptr);
      SendMessageW(okBtn, WM_SETFONT, (WPARAM)font, TRUE);
      SendMessageW(cancelBtn, WM_SETFONT, (WPARAM)font, TRUE);
      SetFocus(st->edit);
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wp);
      if (id == IDOK && st) {
        wchar_t buf[256]{};
        GetWindowTextW(st->edit, buf, 256);
        st->text = buf;
        st->ok = true;
        st->done = true;
        return 0;
      }
      if (id == IDCANCEL && st) {
        st->ok = false;
        st->done = true;
        return 0;
      }
      return 0;
    }
    case WM_CLOSE:
      if (st) {
        st->ok = false;
        st->done = true;
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

bool PromptText(HWND owner, const std::wstring& title, const std::wstring& hint,
                const std::wstring& initial, std::wstring* out) {
  static bool registered = false;
  HINSTANCE hInst = GetModuleHandleW(nullptr);
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PromptProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"MacFolder.Prompt";
    if (!RegisterClassExW(&wc)) return false;
    registered = true;
  }

  PromptState st;
  st.text = initial;
  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  const int w = 366, h = 122;
  const int x = work.left + (work.right - work.left - w) / 2;
  const int y = work.top + (work.bottom - work.top - h) / 2;

  HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MacFolder.Prompt", title.c_str(),
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h, owner, nullptr, hInst,
                              &st);
  if (!hwnd) return false;
  // 说明文字（窗口客户区顶部已经放了 EDIT，说明放在标题里会太长 ⇒ 用静态文本压在 EDIT 上方？）
  //   这里刻意不加额外控件：标题 = 提示（hint 由调用方拼进 title），避免布局再算一遍。
  (void)hint;

  EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);

  MSG msg{};
  while (!st.done && GetMessageW(&msg, nullptr, 0, 0)) {
    if (!IsDialogMessageW(hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  EnableWindow(owner, TRUE);
  DestroyWindow(hwnd);
  SetForegroundWindow(owner);

  if (st.ok && out) *out = st.text;
  return st.ok;
}

// 建一条挂件窗口并接上全部钩子（B6：每个文件夹一份）
bool CreateWidget(AppState* app, size_t index, int x, int y) {
  if (!app) return false;
  mf::FolderConfig* fc = FolderAt(app, index);
  if (!fc) return false;

  HINSTANCE hInst = GetModuleHandleW(nullptr);
  auto widget = std::make_unique<mf::FolderWindow>();
  if (!widget->Create(hInst, x, y)) {
    mf::Log::Error(L"挂件窗口创建失败（文件夹 " + fc->id + L"）");
    return false;
  }
  // B7a-2 C：折射强度（settings.glassStrength 此前“写而不读”，C 段接通材质链）
  widget->SetGlassStrength(app->store.cfg.settings.glassStrength);
  // D67（2026-10-23）：背景模糊（settings.backdropBlur）—— 换算点只有 `theme::FrostForBlur`。
  widget->SetBackdropBlur(app->store.cfg.settings.backdropBlur);
  widget->SetGlassOpacity(app->store.cfg.settings.glassOpacity);
  widget->SetVeilStrength(app->store.cfg.settings.veilStrength);
  // B7b-1（2026-10-24）：主题 —— settings.theme 此前"写而不读"，本轮转成消费方。
  //   auto 由窗口侧读系统 AppsUseLightTheme 解析（Theme.cpp 保持零 Windows 依赖）。
  widget->SetThemeMode(app->store.cfg.settings.theme);
  // 2026-10-25（D74）：任何窗口都不设 WDA；D74 同时停用产品读屏背板，
  //   因此不存在“抓帧把自己拍进去”的自反馈。若将来恢复读屏，不能只加回 WDA ——
  //   那会再次让窗口从用户截图/录屏里消失，必须先找到不依赖 WDA 的方案。
  if (!fc->positions.empty()) widget->RestorePosition(*fc);

  // 图标解析（全部文件夹共用一个 IconService）
  UINT dpi = mf::DpiForWindow(widget->hwnd());
  const int dim = mf::DipToPx(48, dpi) * 2;
  mf::IconService* icons = app->icons.get();
  widget->SetIconResolver([icons, dim](const std::wstring& path) -> std::wstring {
    if (!icons) return std::wstring();
    mf::IconResult r = icons->GetPng(path, dim);
    return r.ok ? r.pngPath : std::wstring();
  });

  const std::wstring ownedRoot = mf::FolderWindow::DefaultOwnedRoot(fc->id);
  std::vector<mf::b5::Item> model;
  if (fc->hasItems) {
    model = mf::b5::FromConfig(*fc, ownedRoot);
    mf::Log::Info(L"B6: 文件夹 " + fc->id + L" 条目来自配置（" + std::to_wstring(model.size()) + L" 项）");
  } else {
    // 配置里没有 items ⇒ 用内置演示条目（B1/B4 沿用；**只在主文件夹**，新建文件夹保持空）
    if (index == 0) {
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
      mf::Log::Info(L"B6: 主文件夹没有 items → 使用内置演示条目");
    }
  }
  widget->SetModel(std::move(model), ownedRoot);

  // 落盘钩子：**按索引**捕获（folders 扩容会让指针失效，索引不会）
  widget->SetPersistHook([app, index](const std::vector<mf::b5::Item>& items) {
    if (mf::FolderConfig* f = FolderAt(app, index)) {
      mf::b5::ToConfig(items, f);
      Persist(app, L"条目变更");
    }
  });
  if (fc->hasItems) mf::b5::ToConfig(widget->model(), fc);   // canonical 化

  // 启动钩子（键盘 1-9 / Enter / 菜单共用）。B6：顺带消费 collapseAfterLaunch（D20）
  widget->SetLaunchHook([app, index](const mf::b5::Item& it, bool admin) {
    mf::LaunchResult r = mf::LaunchService::Launch(it.path, L"", L"", admin);
    // 2026-10-25（P2）：SEE_MASK_NOCLOSEPROCESS 返回的进程句柄归调用方；
    //   产品只关心“起来了没有”，必须立刻关闭，否则每次启动泄漏一个句柄。
    if (r.process) {
      CloseHandle(r.process);
      r.process = nullptr;
    }
    if (!r.ok) {
      mf::Log::Error(L"启动失败: " + it.path + L"  " + r.failureHint);
      return false;
    }
    if (app->store.cfg.settings.collapseAfterLaunch && index < app->widgets.size()) {
      app->widgets[index]->SetExpanded(false);
      mf::Log::Info(L"settings.collapseAfterLaunch=true → 启动成功后收起面板");
    }
    return true;
  });

  // 面板菜单钩子（B6）：需要配置/系统目录/退出 ⇒ 回到 main 处理
  widget->SetPanelMenuHook([app, index](int id) {
    switch (id) {
      case mf::FolderWindow::kPanelMenuNewFolder: {
        // 先落位置再建新文件夹（新窗口位置依赖当前窗口锚点）
        if (mf::FolderConfig* f = FolderAt(app, index)) app->widgets[index]->SavePosition(f);
        mf::FolderConfig nf;
        nf.id = mf::NextFolderId(app->store.cfg);
        nf.name = mf::NextFolderName(app->store.cfg);
        nf.label = nf.name;
        nf.grid = app->store.cfg.settings.grid;   // D2：新建文件夹默认容量
        app->store.cfg.folders.push_back(std::move(nf));
        Persist(app, L"新建文件夹");
        RECT r = app->widgets[index]->rect();
        CreateWidget(app, app->store.cfg.folders.size() - 1, r.left + 80, r.top + 80);
        mf::Log::Info(L"新建程序文件夹: " + app->store.cfg.folders.back().name);
        break;
      }
      case mf::FolderWindow::kPanelMenuRenameFolder: {
        mf::FolderConfig* f = FolderAt(app, index);
        if (!f) break;
        std::wstring name;
        if (PromptText(app->trayWnd, L"重命名文件夹（只改配置里的名字，不动磁盘目录）",
                       L"名称", f->name, &name)) {
          if (name.empty()) {
            mf::Log::Warn(L"重命名文件夹：空名被拒绝");
          } else {
            // 设计-v6 §7.1：`name` 变更**不动** positions 键（键是设备名，与文件夹名无关）
            f->name = name;
            f->label = name;
            if (index < app->widgets.size()) app->widgets[index]->SetLabel(name);
            Persist(app, L"重命名文件夹");
            mf::Log::Info(L"重命名文件夹 → " + name);
          }
        }
        break;
      }
      case mf::FolderWindow::kPanelMenuOpenData:
        OpenDataDir(app->trayWnd);
        break;
      case mf::FolderWindow::kPanelMenuSettings:
        ShowSettings(app, index);
        break;
      case mf::FolderWindow::kPanelMenuExit:
        PostQuitMessage(0);
        break;
      default:
        break;
    }
  });

  // 拖放注册（必须在窗口已创建、线程是 STA 之后）
  {
    std::wstring derr;
    if (!widget->RegisterDropTarget(&derr)) {
      mf::Log::Error(L"B5: 拖放注册失败（拖入/拖出不可用）: " + derr);
    }
  }

  // 网格：每文件夹可覆盖，空则跟随全局 settings.grid（D1/D2）
  const std::wstring gridText = fc->grid.empty() ? app->store.cfg.settings.grid : fc->grid;
  widget->SetGrid(mf::GridFromText(gridText));

  // ---- B7b-4a（2026-10-28）：外投影 ----
  //   12 DIP 是"看得见但不糊"的档：面板圆角 30 DIP，投影带 = 圆角的一半左右，
  //   再大就会像"发光"而不是"影子"。
  //   ⚠ 它让窗口比内容大一圈（四周各 12 DIP），那圈像素只承载投影，**会吃掉鼠标**
  //     （Windows 没有逐像素 alpha 穿透）—— 见 FolderWindow::shadowMarginDip_ 的说明。
  //   ⚠ 产品在这里开启（而不是类里默认 12）：探针大量断言"窗口矩形 == 内容包围盒"，
  //     那条契约在 margin=0 时逐值成立；探针里另有专门一节显式开启它来验接线。
  widget->SetShadowMarginDip(12);

  widget->SetLabel(fc->label);
  widget->RelayoutAndRedraw();
  // 用**索引对齐**而不是 push_back：某个文件夹建窗口失败时，后续索引不能整体前移
  //   （钩子按索引抓 FolderConfig，移位会让两个文件夹互相写对方的条目）
  if (app->widgets.size() <= index) app->widgets.resize(index + 1);
  app->widgets[index] = std::move(widget);
  return true;
}

void SaveAllPositions(AppState* app) {
  if (!app) return;
  for (size_t i = 0; i < app->widgets.size() && i < app->store.cfg.folders.size(); ++i) {
    if (app->widgets[i]) app->widgets[i]->SavePosition(&app->store.cfg.folders[i]);
  }
}

void AddFolderFromUi(AppState* app) {
  if (!app) return;
  SaveAllPositions(app);
  mf::FolderConfig nf;
  nf.id = mf::NextFolderId(app->store.cfg);
  nf.name = mf::NextFolderName(app->store.cfg);
  nf.label = nf.name;
  nf.grid = app->store.cfg.settings.grid;
  app->store.cfg.folders.push_back(std::move(nf));
  Persist(app, L"新建文件夹");

  RECT base{100, 100, 0, 0};
  for (auto& w : app->widgets) {
    if (w) { base = w->rect(); break; }
  }
  CreateWidget(app, app->store.cfg.folders.size() - 1, (int)base.left + 80, (int)base.top + 80);
  mf::Log::Info(L"托盘/管道：新建文件夹 → " + app->store.cfg.folders.back().name);
}

// 启动时把 settings.autostart 与注册表对齐（默认关：只在**不一致**时才动注册表）
void ApplyAutostart(const mf::ConfigStore& store) {
  const bool want = store.cfg.settings.autostart;
  const bool have = mf::Autostart::IsEnabled();
  if (want == have) {
    mf::Log::Info(std::wstring(L"自启: 已是预期状态（") + (want ? L"开" : L"关") + L"）");
    return;
  }
  std::wstring err;
  if (!mf::Autostart::SetEnabled(want, &err)) {
    mf::Log::Error(L"自启: 应用失败 " + err);
  } else {
    mf::Log::Info(std::wstring(L"自启: 按 settings.autostart=") + (want ? L"true" : L"false") +
                  L" 已同步注册表（HKCU Run）");
  }
}

void RegisterGlobalHotkey(AppState* app) {
  if (!app || !app->trayWnd) return;
  const std::wstring text = app->store.cfg.settings.hotkey;
  mf::HotkeySpec spec = mf::ParseHotkey(text);
  if (!spec.ok) {
    // 配置侧已校验过；到这里还不合法说明是"校验后又被改坏"的极端情况
    mf::Log::Warn(L"热键: settings.hotkey=\"" + text + L"\" 无法解析 → 用默认键位");
    spec = mf::ParseHotkey(mf::kDefaultHotkey);
  }
  if (!spec.ok) {
    mf::Log::Error(L"热键: 连默认键位都解析失败（不该发生）");
    return;
  }
  if (RegisterHotKey(app->trayWnd, 1, spec.mods, spec.vk)) {
    app->hotkeyRegistered = true;
    mf::Log::Info(L"热键: 已注册 " + mf::FormatHotkey(spec) + L"（RegisterHotKey，非钩子）");
    return;
  }
  // 冲突：**不静默失败**（设计-v6 §7.10）
  // B6b：面板已交付 ⇒ 提示必须指向可点的入口，不能再让用户手改 folders.json
  //   （旧文案"设置面板随 B6b 交付"在 B6b 之后就是错话，见 known-issues §61）。
  const std::wstring msg = L"全局热键 " + mf::FormatHotkey(spec) +
                           L" 被其它程序占用。请打开「设置 → 行为 → 全局热键」换一个组合键"
                           L"（点「录制」按一次即可，改完立即重新注册）。";
  mf::Log::Error(L"热键: 注册失败（被占用）: " + mf::FormatHotkey(spec));
  if (app->tray.created()) app->tray.ShowBalloon(L"热键冲突", msg);
}

void ReRegisterHotkey(AppState* app) {
  if (!app || !app->trayWnd) return;
  if (app->hotkeyRegistered) {
    UnregisterHotKey(app->trayWnd, 1);
    app->hotkeyRegistered = false;
  }
  RegisterGlobalHotkey(app);
}

// 设置面板的每一次改动：先落盘，再应用有副作用的字段（热键 / 自启）。
//   为什么副作用放在这里而不是面板里：面板不认识注册表与消息窗口（依赖方向单向）。
void ApplySettingsChange(AppState* app, const std::wstring& what) {
  if (!app) return;
  Persist(app, (L"设置:" + what).c_str());
  if (what == L"hotkey") {
    ReRegisterHotkey(app);
    if (!app->hotkeyRegistered) {
      app->tray.ShowBalloon(L"热键冲突",
                            L"新热键被其它程序占用。请换一个组合键（面板里可重新录制）。");
    }
  } else if (what == L"autostart") {
    std::wstring err;
    if (!mf::Autostart::SetEnabled(app->store.cfg.settings.autostart, &err)) {
      mf::Log::Error(L"设置: 自启应用失败 " + err);
    }
  } else if (what == L"glassStrength") {
    // B7a-2 C：折射强度改即生效（正展开的窗口会重订阅抓帧并重建位移场）
    for (auto& w : app->widgets) {
      if (w) w->SetGlassStrength(app->store.cfg.settings.glassStrength);
    }
  } else if (what == L"backdropBlur") {
    // D67：背景模糊改即生效。σ 是在抓帧线程的回调里**按值捕获**的 ⇒ 必须重订阅，
    //   只改渲染参数不会改变已经算好的背板（观感上就是"滑块拖了没反应"）。
    for (auto& w : app->widgets) {
      if (w) w->SetBackdropBlur(app->store.cfg.settings.backdropBlur);
    }
  } else if (what == L"glassOpacity") {
    // G4：GPU 玻璃体不透明度改即生效（渲染参数，下一帧直接用）
    for (auto& w : app->widgets) {
      if (w) w->SetGlassOpacity(app->store.cfg.settings.glassOpacity);
    }
  } else if (what == L"veilStrength") {
    for (auto& w : app->widgets) {
      if (w) w->SetVeilStrength(app->store.cfg.settings.veilStrength);
    }
  } else if (what == L"theme") {
    // B7b-1：主题改即生效。纯内容色（条目名/缺图标兜底/空态），不重订阅抓帧、不重建玻璃贴图。
    for (auto& w : app->widgets) {
      if (w) w->SetThemeMode(app->store.cfg.settings.theme);
    }
  }
  mf::Log::Info(L"设置: " + what + L" 已生效并落盘");
}

// 三个入口（托盘「设置」/ 面板右键「设置」/ 收起态图标右键「设置」）都走这里
void ShowSettings(AppState* app, size_t anchorIndex) {
  if (!app) return;
  if (!app->settings) {
    app->settings = std::make_unique<mf::SettingsWindow>();
    mf::SettingsWindow::Deps d;
    d.store = &app->store;
    d.onChanged = [app](const std::wstring& what) { ApplySettingsChange(app, what); };
    d.onOpenDataDir = [app]() { OpenDataDir(app->trayWnd); };
    if (!app->settings->Create(GetModuleHandleW(nullptr), std::move(d))) {
      mf::Log::Error(L"设置面板创建失败");
      app->settings.reset();
      return;
    }
  }
  app->settingsAnchor = (anchorIndex < app->widgets.size()) ? anchorIndex : 0;
  RECT anchor{};
  UINT dpi = mf::SystemDpi();
  if (app->settingsAnchor < app->widgets.size() && app->widgets[app->settingsAnchor]) {
    anchor = app->widgets[app->settingsAnchor]->rect();
    dpi = mf::DpiForWindow(app->widgets[app->settingsAnchor]->hwnd());
  } else {
    const RECT work = mf::WorkAreaForPoint(POINT{0, 0});
    anchor = RECT{work.left + 260, work.top + 300, work.left + 356, work.top + 396};
  }
  const RECT work = mf::WorkAreaForPoint(POINT{anchor.left, anchor.top});
  app->settings->ShowAt(anchor, work, dpi);
}

void HandleAppCmd(AppState* app, AppCmd cmd) {
  if (!app) return;
  switch (cmd) {
    case AppCmd::Show:
      SetAllVisible(app, true);
      break;
    case AppCmd::Hide:
      SetAllVisible(app, false);
      break;
    case AppCmd::Toggle:
      SetAllVisible(app, !AnyVisible(app));
      break;
    case AppCmd::NewFolder:
      AddFolderFromUi(app);
      break;
    case AppCmd::Settings:
      ShowSettings(app, 0);
      break;
    case AppCmd::About:
      ShowAbout(app->trayWnd);
      break;
    case AppCmd::Quit:
      mf::Log::Info(L"退出（管道/托盘指令）");
      PostQuitMessage(0);
      break;
    case AppCmd::None:
    default:
      mf::Log::Warn(L"收到未知指令");
      break;
  }
}

void HandleTrayCommand(UINT cmd) {
  AppState* app = g_app;
  if (!app) return;
  switch (cmd) {
    case mf::TrayHost::kMenuShowAll:
      SetAllVisible(app, true);
      break;
    case mf::TrayHost::kMenuHideAll:
      SetAllVisible(app, false);
      break;
    case mf::TrayHost::kMenuNewFolder:
      AddFolderFromUi(app);
      break;
    case mf::TrayHost::kMenuSettings:
      ShowSettings(app, 0);
      break;
    case mf::TrayHost::kMenuAbout:
      ShowAbout(app->trayWnd);
      break;
    case mf::TrayHost::kMenuExit:
      mf::Log::Info(L"托盘: 退出");
      PostQuitMessage(0);
      break;
    default:
      break;
  }
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  AppState* app = g_app;
  switch (msg) {
    case WM_TRAY: {
      if (LOWORD(lp) == WM_RBUTTONUP && app) {
        POINT pt{};
        GetCursorPos(&pt);   // 读光标位置不算注入输入（附录 C 禁的是 SendInput 一类）
        app->tray.ShowMenu(pt, HandleTrayCommand);
      }
      return 0;
    }
    case WM_APP_CMD:
      if (app) HandleAppCmd(app, (AppCmd)(int)wp);
      return 0;
    case WM_HOTKEY:
      if (app) {
        mf::Log::Info(L"热键: 收到 WM_HOTKEY → 切换显示/隐藏");
        SetAllVisible(app, !AnyVisible(app));
      }
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

int RunApp(bool trialMode, const std::wstring& labelArg, bool hasLabelArg, bool animOff,
           const std::wstring& autostartArg, const std::wstring& configPath, bool expandAll) {
  HINSTANCE hInst = GetModuleHandleW(nullptr);

  // 单实例：第二个实例把指令转给首实例后自己退出
  if (mf::SingleInstance::Acquire() == mf::SingleInstance::Role::Secondary) {
    mf::Log::Info(L"已是运行中的实例 → 转发指令并退出");
    mf::SingleInstance::SendToPrimary(L"show");
    return 0;
  }

  AppState app;
  g_app = &app;
  app.trialMode = trialMode;

  // 配置（B6：settings + folders[]；schema 1→2 迁移在 Load 内完成）
  //   --config=<路径>：夹具/诊断用（bench 要 3 文件夹 × 30 项，不能拿用户的真实配置做采样）
  if (!configPath.empty()) app.store.path = configPath;
  std::wstring err;
  // ⚠ B1 复检：Load 失败时**不得**在退出时把默认配置写回去 ——
  //   否则"配置文件读取失败（占用/权限/超限/损坏）"会被一次 Save 变成"用户配置被默认值覆盖"。
  if (!app.store.Load(&err)) {
    mf::Log::Error(L"配置载入失败，用默认继续（**本次不落盘**，避免覆盖原配置）: " + err);
    app.store = mf::ConfigStore{};
    app.store.cfg.settings = mf::Settings{};
    mf::NormalizeAppConfig(&app.store.cfg);
    app.allowSave = false;
    app.configBroken = true;
  }

  // --autostart=on|off：唯一"用户显式同意"的入口（B6b 之前没有设置面板）
  if (!autostartArg.empty()) {
    const bool on = (autostartArg == L"on" || autostartArg == L"1" || autostartArg == L"true");
    app.store.cfg.settings.autostart = on;
    std::wstring aerr;
    if (mf::Autostart::SetEnabled(on, &aerr)) {
      mf::Log::Info(std::wstring(L"--autostart=") + (on ? L"on" : L"off") + L" 已写入 HKCU Run 并落盘");
      Persist(&app, L"--autostart");
    } else {
      mf::Log::Error(L"--autostart 应用失败: " + aerr);
    }
  } else {
    // 普通启动：使注册表与配置一致（默认关 —— 不一致时才动注册表）
    ApplyAutostart(app.store);
  }

  // 迁移（KI-032 / D73）：备份已在 Load 里做好（仅 1→2 有备份），这里把 schema 3 写回
  if (app.store.migratedFromV1() || app.store.migratedFromV2()) {
    if (app.store.migratedFromV1()) {
      mf::Log::Info(L"schema 1→2 迁移：备份 " + app.store.migrationBackupPath() +
                    L"，写回 schema 3");
    }
    if (app.store.migratedFromV2()) {
      mf::Log::Info(L"schema 2→3 迁移：settings.theme 已归正为 dark，写回 schema 3");
    }
    Persist(&app, L"schema 迁移写回");
  }

  RECT work = mf::WorkAreaForPoint(POINT{0, 0});
  app.icons = std::make_unique<mf::IconService>(mf::ConfigStore::DefaultRoot() + L"\\icons");

  // ---- 多文件夹：每个 folders[] 一条挂件窗口 ----
  for (size_t i = 0; i < app.store.cfg.folders.size(); ++i) {
    const int x = work.left + 200 + (int)i * 80;
    const int y = work.top + 200 + (int)i * 80;
    if (!CreateWidget(&app, i, x, y)) {
      mf::Log::Error(L"文件夹 " + app.store.cfg.folders[i].id + L" 的窗口没建起来（其余继续）");
    }
  }
  bool anyWidget = false;
  for (auto& w : app.widgets) anyWidget = anyWidget || (w != nullptr);
  if (!anyWidget) {
    mf::Log::Error(L"没有任何挂件窗口可用 → 退出");
    return 1;
  }

  // ---- B7a-2：抓帧服务进生命周期（B7a-1 交付本体；无订阅者时 duplication 立即释放、空闲 0.00%）----
  //   订阅由消费者（材质链）在展开/动画期间建立；这里只负责"服务活着 + 退出时干净停"。
  app.capture = std::make_unique<mf::CaptureService>();
  {
    std::wstring cerr;
    if (!app.capture->Start(mf::CaptureService::Options{}, &cerr)) {
      mf::Log::Warn(L"抓帧服务启动失败（材质将走保底路径）: " + cerr);
      app.capture.reset();
    }
  }
  if (app.capture) {
    for (auto& w : app.widgets) {
      if (w) w->SetCaptureService(app.capture.get());
    }
  }

  // ---- 动画开关（2026-10-15 口径）----
  if (animOff) {
    for (auto& w : app.widgets) if (w) w->SetForceAnimations(false);
    mf::Log::Info(L"RunApp: --no-anim 生效（显式关闭展开/收起动画）");
  }

  // --expand-all：把全部面板展开（A4「展开态」采样要用；也是诊断多文件夹布局的开关）
  if (expandAll) {
    for (auto& w : app.widgets) {
      if (w) w->SetExpanded(true);
    }
    mf::Log::Info(L"--expand-all 生效：全部面板展开（A4 展开态采样）");
  }

  // ---- B4k：--label 只改主文件夹（多文件夹改名走面板菜单）----
  if (hasLabelArg) {
    mf::FolderConfig* f0 = FolderAt(&app, 0);
    if (f0 && !app.widgets.empty() && app.widgets[0]) {
      f0->label = labelArg;
      app.widgets[0]->SetLabel(labelArg);
      Persist(&app, L"--label");
      mf::Log::Info(L"--label 已生效并落盘: \"" + labelArg + L"\"");
    }
  }

  // 托盘（隐藏消息窗口承载回调）
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = TrayWndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"MacFolder.TrayHost";
  RegisterClassExW(&wc);
  app.trayWnd = CreateWindowExW(0, L"MacFolder.TrayHost", L"MacFolder", 0, 0, 0, 0, 0, nullptr,
                                nullptr, hInst, nullptr);
  app.tray.Create(app.trayWnd, WM_TRAY, nullptr, L"MacFolder 程序文件夹");

  // KI-269：配置损坏时**必须让用户知道**（否则"改了不保存"看起来就是程序有 bug）。
  //   气泡是最轻的告知手段：不阻塞、不打断、失败也不影响启动（ShowBalloon 自己吞错误）。
  if (app.configBroken && app.tray.created()) {
    app.tray.ShowBalloon(
        L"配置文件无法读取",
        L"已用默认设置启动，且**本次运行不会保存**任何位置/设置改动。"
        L"原文件未被覆盖。请检查 %APPDATA%\\MacFolder\\folders.json（可能是损坏、只读或被占用）。");
    mf::Log::Warn(L"KI-269: 配置处于只读降级态，已向用户弹出气泡告知");
  }

  // F1 全局热键（默认 Ctrl+Alt+Space；冲突时提示改键）
  RegisterGlobalHotkey(&app);

  // 单实例管道：指令**不在这里直接动 UI**，投给消息循环处理
  mf::SingleInstance::StartServer([](std::wstring cmd) {
    mf::Log::Info(L"收到管道指令: " + cmd);
    if (!g_app || !g_app->trayWnd) return;
    const AppCmd c = ParseAppCmd(cmd);
    PostMessageW(g_app->trayWnd, WM_APP_CMD, (WPARAM)(int)c, 0);
  });

  if (trialMode) {
    mf::Log::Info(L"—— 试用模式（B6）——");
    mf::Log::Info(L"· 托盘右键：显示全部 / 隐藏全部 / 新建文件夹 / 设置 / 关于 / 退出");
    mf::Log::Info(L"· 面板空白处右键：展开/收起 · 新建程序文件夹 · 重命名 · 排序方式 · 打开数据文件夹 · 设置 · 退出");
    mf::Log::Info(L"· Ctrl+Alt+Space：显示/隐藏全部（可在 folders.json 的 settings.hotkey 改）");
    mf::Log::Info(L"· 多个文件夹 = 桌面上多个图标块，位置各自记忆");
    mf::Log::Info(L"· 日志在 %APPDATA%\\MacFolder\\MacFolder-*.log");
  }

  mf::Log::Info(L"MacFolder 已启动（B6：多文件夹 " + std::to_wstring(app.widgets.size()) +
                L" 个），进入消息循环");

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  // 退出前落盘位置（每个文件夹各存自己的那一份）
  SaveAllPositions(&app);
  Persist(&app, L"退出保存位置");
  // ⚠ 必须在返回前停掉并 join 管道线程（B1 复检：否则 std::terminate → 0xC0000409）
  mf::SingleInstance::StopServer();
  if (app.hotkeyRegistered) UnregisterHotKey(app.trayWnd, 1);
  if (app.capture) app.capture->Stop();
  if (app.settings) app.settings->Destroy();
  app.tray.Remove();
  for (auto& w : app.widgets) {
    if (w) w->Destroy();
  }
  app.widgets.clear();
  mf::Log::Info(L"MacFolder 退出");
  g_app = nullptr;
  return 0;
}

}  // namespace

int wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int) {
  // 命令行只解析一次：下面既要用它决定呈现层，也要用它决定"这次是不是夹具调用"
  //   （夹具的日志不该写进用户数据目录，见 FixtureLogDir）。
  mf::CmdLine cl = mf::CmdLine::Parse(lpCmdLine ? lpCmdLine : L"");

  // G2：`--dcomp` 启用 DirectComposition 呈现层（实验；默认 ULW —— 节拍回归未解决，
  //  见 known-issues §73）。必须在第一个 FolderWindow 创建之前。
  mf::FolderWindow::EnableDCompPresentation(cl.Has(L"dcomp"));
  mf::LogConfig lc;
  lc.alsoStdout = true;
  lc.dir = cl.IsProbeRun() ? FixtureLogDir() : LogDirForApp();
  mf::Log::Init(lc);
  // KI-263（2026-10-30）：崩溃可观测性。必须在最早期安装 —— 越晚装，越有可能在
  //   "启动阶段崩"这个最难复现的窗口里什么都不留下。清理旧 dump 也在这一步（启动时）。
  mf::InstallCrashHandler();

  // COM/OLE 必须在任何 WIC/Shell/D2D 调用之前初始化（实现与理由见 common/Com.h）。
  mf::ComScope com;
  if (FAILED(com.hr)) {
    mf::Log::Error(std::wstring(L"OleInitialize 失败（COM/OLE 不可用）: ") + mf::HrText(com.hr));
  }

  const bool trialMode = cl.Has(L"trial");

  // DPI 感知必须在创建任何窗口之前（设计-v4 §5.1）
  mf::EnablePerMonitorDpiAwareness();

  int rc = 0;
  if (cl.Has(L"crash-test")) {
    // KI-263 自检：制造一次"无人处理的 ACCESS_VIOLATION"，验证 minidump 真的落盘。
    //   用 RaiseException 而不是写空指针：后者在 Release 下有可能被优化掉，
    //   门禁就会变成"恒绿夹具"（写了断言却测不到东西）。
    //   这是唯一允许制造崩溃的入口；它不进 RunApp，不碰单实例与配置。
    mf::Log::Info(L"crash-test: 故意抛出 ACCESS_VIOLATION（验证 minidump）");
    ::RaiseException(0xC0000005u, 0, 0, nullptr);
    rc = 1;   // 不会执行到这里
  } else if (cl.Has(L"probe-desktop-layer")) {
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
    rc = mf::RunTestDrop(cl.Get(L"test-drop-break", L"drop-break-out"), true);
  } else if (cl.Has(L"test-undo")) {
    rc = mf::RunTestUndo(cl.Get(L"test-undo", L"undo-out"), cl.Has(L"test-undo-break"));
  } else if (cl.Has(L"test-undo-break")) {
    rc = mf::RunTestUndo(cl.Get(L"test-undo-break", L"undo-break-out"), true);
  } else if (cl.Has(L"test-config")) {
    rc = mf::RunTestConfig(cl.Get(L"test-config", L"config-out"), cl.Has(L"test-config-break"));
  } else if (cl.Has(L"test-config-break")) {
    rc = mf::RunTestConfig(cl.Get(L"test-config-break", L"config-break-out"), true);
  } else if (cl.Has(L"test-app")) {
    rc = mf::RunTestApp(cl.Get(L"test-app", L"app-out"), cl.Has(L"test-app-break"));
  } else if (cl.Has(L"test-app-break")) {
    rc = mf::RunTestApp(cl.Get(L"test-app-break", L"app-break-out"), true);
  } else if (cl.Has(L"test-settings")) {
    rc = mf::RunTestSettings(cl.Get(L"test-settings", L"settings-out"),
                             cl.Has(L"test-settings-break"));
  } else if (cl.Has(L"test-settings-break")) {
    rc = mf::RunTestSettings(cl.Get(L"test-settings-break", L"settings-break-out"), true);
  } else if (cl.Has(L"test-capture")) {
    rc = mf::RunTestCapture(cl.Get(L"test-capture", L"capture-out"),
                            cl.Has(L"test-capture-break"));
  } else if (cl.Has(L"test-capture-break")) {
    rc = mf::RunTestCapture(cl.Get(L"test-capture-break", L"capture-break-out"), true);
  } else if (cl.Has(L"dump-widget")) {
    rc = mf::RunDumpWidget(cl.Get(L"dump-widget", L"dump-out"));
  } else if (cl.Has(L"test-material")) {
    rc = mf::RunTestMaterial(cl.Get(L"test-material", L"material-out"),
                             cl.Has(L"test-material-break"));
  } else if (cl.Has(L"probe-gpu-glass")) {
    // 2026-10-22：GPU 液态玻璃内核（D3D11 + 内嵌 HLSL）出图对照：CPU / GPU / 无折射三张
    rc = mf::RunProbeGpuGlass(cl.Get(L"probe-gpu-glass", L"gpu-glass-out"));
  } else if (cl.Has(L"capture-region")) {
    // G4 临时验证：--capture-region=x,y,w,h,out.png —— 抓屏一次（验证 GPU 玻璃上屏）
    const std::wstring spec2 = cl.Get(L"capture-region", L"0,0,100,100,out.png");
    const int cx = _wtoi(spec2.c_str());
    const int c1 = (int)spec2.find(L',');
    const int c2 = (int)spec2.find(L',', c1 + 1);
    const int c3 = (int)spec2.find(L',', c2 + 1);
    const int c4 = (int)spec2.find(L',', c3 + 1);
    RECT r{ cx, _wtoi(spec2.c_str() + c1 + 1), _wtoi(spec2.c_str() + c2 + 1),
            _wtoi(spec2.c_str() + c3 + 1) };
    const std::wstring outP = spec2.c_str() + c4 + 1;
    std::vector<unsigned char> bgra;
    int cw = 0, ch = 0;
    const bool okC = mf::CaptureRegionToBgra(r, &bgra, &cw, &ch);
    std::wstring e2;
    const bool okP = okC && mf::WriteBgraToPng(bgra, cw, ch, outP, &e2);
    mf::Log::Info(std::wstring(L"capture-region: ") + (okP ? L"ok " : L"FAIL ") + outP);
    rc = okP ? 0 : 1;
  } else if (cl.Has(L"probe-dcomp-show")) {
    // G1：DComp 可见性证明（D64 遗留门禁）—— 裸窗呈现图案 + 桌面实拍逐点核对
    rc = mf::RunProbeDcompShow(cl.Get(L"probe-dcomp-show", L"dcomp-show-out"));
  } else if (cl.Has(L"probe-desktop-snapshot")) {
    // C1（2026-10-25）：桌面宿主快照能否作为“面板背后的背景”源
    rc = mf::RunProbeDesktopSnapshot(cl.Get(L"probe-desktop-snapshot", L"snapshot-out"));
  } else if (cl.Has(L"probe-glass-snapshot")) {
    // D77（2026-10-25）：宿主快照背板的视觉 A/B（桌面 / 背板 / 有背板 / 无背板）
    rc = mf::RunProbeGlassSnapshot(cl.Get(L"probe-glass-snapshot", L"glass-snapshot-out"));
  } else if (cl.Has(L"probe-glass-snapshot-break")) {
    // 门禁 0（双向证明）：故意不把背板喂给着色器 ⇒ 两条核心断言必须报红
    rc = mf::RunProbeGlassSnapshot(cl.Get(L"probe-glass-snapshot-break", L"glass-snapshot-break-out"),
                                   true);
  } else if (cl.Has(L"test-crash")) {
    rc = mf::RunTestCrash(cl.Get(L"test-crash", L"crash-out"), cl.Has(L"test-crash-break"));
  } else if (cl.Has(L"test-crashdump")) {
    // KI-263：spawn 一个 `--crash-test` 子进程，断言它留下有效 minidump
    rc = mf::RunTestCrashDump(cl.Get(L"test-crashdump", L"crashdump-out"));
  } else if (cl.Has(L"test-crash-break")) {
    rc = mf::RunTestCrash(cl.Get(L"test-crash-break", L"crash-break-out"), true);
  } else if (cl.Has(L"save-loop")) {
    // A5 夹具的子进程：一直原子写，父进程会在随机时刻强杀它
    rc = mf::RunSaveLoop(cl.Get(L"save-loop", L""));
  } else if (cl.Has(L"help")) {
    mf::Log::Info(L"MacFolder 探针/测试开关（B1 + B2′ + B4 + B5 + B6）：");
    mf::Log::Info(L"  --probe-desktop-layer / --probe-duplication / --probe-dwm-backdrop / --probe-glass-chain");
    mf::Log::Info(L"  --probe-desktop-snapshot=<目录>  C1：桌面宿主快照（壁纸+图标，不含本窗口）");
    mf::Log::Info(L"  --probe-shots / --probe-icons / --probe-shortcuts / --test-launch");
    mf::Log::Info(L"  --test-layout / --test-render / --test-widget / --test-drop / --test-undo");
    mf::Log::Info(L"  --test-config=<目录>     B6：settings 全字段 + folders[] + schema 1→2 迁移（含对抗输入）");
    mf::Log::Info(L"  --test-config-break     同上，故意把期望改错（门禁 0）");
    mf::Log::Info(L"  --test-app=<目录>        B6：热键解析/注册冲突 · 自启开关 · 托盘 6 项 · 面板 7 项 · 文件夹命名");
    mf::Log::Info(L"  --test-app-break        同上，门禁 0");
    mf::Log::Info(L"  --test-crash=<目录>      A5：强杀子进程 10 次，配置零损坏");
    mf::Log::Info(L"  --test-crash-break      同上，门禁 0");
    mf::Log::Info(L"  --save-loop=<目录>       A5 子进程模式（无限原子写，供强杀）");
    mf::Log::Info(L"  --trial                 B6 试用模式：打印多文件夹/菜单/热键说明");
    mf::Log::Info(L"  --label=<名字>          主文件夹的收起态标签（并持久化）");
    mf::Log::Info(L"  --autostart=on|off      开机自启（HKCU Run；**默认关**，此参数即用户同意）");
    mf::Log::Info(L"  --no-anim               显式关闭展开/收起动画");
    mf::Log::Info(L"  --config=<路径>         夹具/诊断：指定配置文件（默认 %APPDATA%\\MacFolder\\folders.json）");
    mf::Log::Info(L"  --expand-all            诊断：启动后把全部面板展开（A4 展开态采样）");
    mf::Log::Info(L"  --test-settings=<目录>  B6b：设置面板逐字段往返 + 定位 clamp + 三入口；可加 --test-settings-break");
    mf::Log::Info(L"  --test-capture=<目录>   B7a-1：抓帧服务（成本拆分/零帧/自反馈/重建/跨屏）；可加 --test-capture-break");
    mf::Log::Info(L"  --test-material=<目录>  B7a-2：CPU 材质链（模糊/饱和/圆角距离/三尺寸耗时）；可加 --test-material-break");
    mf::Log::Info(L"  --version               版本信息");
  } else if (cl.Has(L"version")) {
    mf::Log::Info(L"MacFolder B6 + B6b (schema 2 full, settings panel) build 0.3.0");
  } else {
    rc = RunApp(trialMode, cl.Get(L"label", L""), cl.Has(L"label"), cl.Has(L"no-anim"),
                cl.Get(L"autostart", L""), cl.Get(L"config", L""), cl.Has(L"expand-all"));
  }

  mf::Log::Shutdown();
  return rc;
}
