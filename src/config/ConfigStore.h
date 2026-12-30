#pragma once
// MacFolder · config/ConfigStore.h
// 口径演进：
//   B1  只写「位置最小配置」（schema 2 的 positions 映射 + lastMonitor）。
//   B5  补 `items[]`（A2/A11/A14/A15 的"落盘正确"挂在它上面）。
//   **B6（2026-10-21）补齐全量**：`settings` 全字段（设计-v6 §7.1.1 唯一口径）+ 多文件夹
//        `folders[]` + `schema 1→2` 迁移（KI-032）+ 原子写保留 `folders.json.bak`。
//
// 两处**刻意的取舍**（施工期踩过/审计过的坑，不要"顺手改回去"）：
//   1. 兼容 B5 写出的 `"folder": {...}` 单数形态：B5 已实际落盘过这种文件，
//      若不兼容，升级到 B6 后用户的位置与条目会**整体丢失**（静默）。读侧容忍、写侧只写 `folders[]`。
//   2. `hasItems` 语义不变：`items` 字段缺失 ⇒ "未配置（用内置默认条目）"；
//      只有**显式写过** items 才按配置为准。否则一次纯位置保存就能把面板条目清空。

#include <string>
#include <utility>
#include <vector>

#include <windows.h>

namespace mf {

struct Position {
  int x = 0;
  int y = 0;
};

// 一个条目。字段对齐设计-v6 §7.1 的 `items[]` 元素：
//   { "path": "…", "order": 0, "display": "", "icon": "" }
//   注：磁盘上 **`order` 是权威顺序**（A11「顺序落盘正确」按它判），`items` 数组顺序只用于
//   稳定输出；两者在 Save 时由 `NormalizeItems()` 强制一致（order = 0..n-1，数组按 order 排）。
struct ConfigItem {
  std::wstring path;      // 条目指向的路径（.exe / .lnk / .url / 文档 / owned 副本）
  int order = 0;          // 顺序（0 起，连续无洞）
  std::wstring display;   // 覆盖显示的标题（空 = 用文件名）
  std::wstring icon;      // 覆盖图标路径（空 = 从 path 取）
};

// ---------------------------------------------------------------------------
// B6：全局 settings（字段见下方定义，D60 已删除 expand）
// ---------------------------------------------------------------------------
// ⚠ "写而不读"标注（设计-v6 §7.1.1 纪律 2 / §7.11 纪律 3）——**禁止**把"字段能存"读成"已生效"：
//   · theme          → **已消费（D73，2026-10-24）**：`FolderWindow::SetThemeMode` →
//                       `theme::ContentFor(dark)`；默认 `auto`→`dark` + schema 2→3 一次性归正
//   · glassStrength  → **已消费（B7a-2 C，2026-10-22）**：`Material::GlassParamsForStrength`
//                       把 0–1 换算成 n / bezel；UI 滑块 0–100 ↔ 0–1 的换算只在 UI 层
//   · backdropBlur   → **已消费（D67，2026-10-23）**：`theme::FrostForBlur` 把 0–1 换算成
//                       σ(DIP) 与 saturate，交给抓帧线程的 `PrepareBackdrop`
//   · coexistWarn    → 随 **F20 缓议**预留
//   · portable       → 随 **F13 缓议**预留（B6 不切数据根，见 DataRoot()）
//   · onboardingDone → 随 **F10 缓议**预留
//   · （`expand` 已于 2026-10-21 按 D60 **从 schema 删除** —— 见下方说明。）
// 真正在 B6 起生效的：grid（新建文件夹默认值）/ collapseAfterLaunch / hotkey / autostart。
//
// ⚠ **D60（2026-10-21）：`expand` 字段已删除**。来龙去脉：
//   D1 定义了"展开方向 down/right"，D28 改默认值，**D29 把方向概念整体删除**
//   （面板改为以块中心对称放大），但 schema 里的 `settings.expand` 与
//   `folders[].appearance.expand` 一直留着、且没有任何消费方 —— 即 KI-197。
//   删除后：读侧**容忍**旧配置里的该键（忽略并记一条日志），写侧不再输出；
//   不做 schema 版本跳变（它从未影响过任何行为，删它不改变结构语义）。
struct Settings {
  // dark | light | auto
  //   ⚠ 2026-10-24（D73 + 用户选 A）：默认从 `auto` 改成 **`dark`**。
  //     理由：桌面挂件的内容色该由**壁纸**决定，而 `auto` 现在读的是系统 `AppsUseLightTheme` ——
  //     系统浅色的机器会把 iOS 桌面文件夹那套「白字 + 投影」变成深字（用户实测不喜欢）。
  //     `auto` 仍然可选（想跟系统的人自己选）。
  //   老配置（schema 2）里那个 `auto` **从未生效过**（theme 直到 D73 才被消费），
  //     所以 2→3 迁移把它一次性归正为 `dark`，不动用户**显式**选过的 dark/light。
  std::wstring theme = L"dark";
  double glassStrength = 0.5;                // 0–1 归一化
  // D67（2026-10-23）：背景模糊度（0–1）。0 = 背后像素原样透上来（上一版的观感），
  //   1 = σ≈12 DIP（背景只剩色块）。默认 0.6 → σ≈4.3 DIP，是"看得出玻璃、又认得出背后"的档。
  double backdropBlur = 0.6;
  // G4（2026-10-23）：GPU 玻璃观感滑块（--dcomp 模式生效；ULW 走 CPU 链不受影响）。
  //   glassOpacity = 玻璃体不透明度（0–1；越低越透，0.68 = 32% 真透）。
  //   veilStrength = 顶部白纱权重系数（0–1；1 = theme 原值，0.5 = 减半）。
  double glassOpacity = 0.68;
  double veilStrength = 0.5;
  std::wstring grid = L"3x3";                // 3x3 | 4x4 | 5x4（仅新建文件夹默认值）
  std::wstring windowMode = L"zoom";         // zoom | fixed（全局默认窗口模式）
  bool collapseAfterLaunch = false;          // D20：默认不收起
  std::wstring hotkey = L"Ctrl+Alt+Space";   // D15
  bool coexistWarn = true;                   // 写而不读（F20 缓议）
  bool portable = false;                     // 写而不读（F13 缓议）
  bool onboardingDone = false;               // schema v3 兼容保留，读写往返（F10 缓议）
  bool autostart = false;                    // D4：默认关，开启需用户单独同意
};

// 一个文件夹（原 B1/B5 的 MiniConfig —— 那实际上是"单文件夹"配置。
//   B6 起它只是 AppConfig 的一个元素，**不再持有 schema 字段**）。
struct FolderConfig {
  std::wstring id = L"g-01";
  std::wstring name = L"程序文件夹";
  // B4k（D23）：收起态块底部标签（用户可自定义；空 = 不显示标签）。
  std::wstring label = L"文件夹";
  // 新建和改名时同步；旧配置仍可分别保存名称和收起态标签。
  void SetDisplayName(std::wstring text) {
    name = text;
    label = std::move(text);
  }
  std::wstring lastMonitor;                                  // \\.\DISPLAY1
  std::vector<std::pair<std::wstring, Position>> positions;   // (monitor-id, pos)
  // 每文件夹可覆盖项（设计-v6 §7.1：appearance 只剩 `grid`，FD-06）。
  //   空串 = 跟随全局 settings.grid（D2 的"全局默认 + 每文件夹覆盖"）。
  //   ⚠ 旧的 `appearance.expand` 已随 D60 删除（读侧忽略 + 记日志）。
  std::wstring grid;
  // 每文件夹可覆盖窗口模式：空串 = 跟随全局 settings.windowMode；显式 "zoom" / "fixed" 覆盖本文件夹。
  std::wstring windowMode;
  // schema v3 兼容保留，两个字段均读写往返。owned 为托管目录，mirror 为镜像目录（D3 暂不切换）。
  std::wstring sourceMode = L"owned";
  std::wstring sourcePath;
  // **空 vector = 未配置**（沿用代码内置条目，见 main.cpp）；hasItems = true 表示"以配置为准"。
  std::vector<ConfigItem> items;
  bool hasItems = false;
};

// 顶层配置（schema 3）
//   v3 的唯一变化 = `settings.theme` 的默认值语义（D73）：2→3 迁移把"从未生效过"的
//   `theme:"auto"` 归正成 `dark`。结构未变（没有增删字段），版本号只用来标记"该归正做过了"，
//   否则用户只要在面板里再选一次 auto 就又会被下一次载入改掉。
struct AppConfig {
  int schema = 3;
  Settings settings;
  std::vector<FolderConfig> folders;
};

// 把 items 规范化到"order = 0..n-1、数组按 order 升序、order 相同时保持原相对次序"。
//   纯函数（无 IO），供 Save 与测试共用 —— 断言与产品走**同一份**实现（KI-102 纪律）。
void NormalizeItems(FolderConfig* folder);

// 窗口模式纯函数（产品与夹具共用）：
//   NormalizeWindowMode: 合法值为 "zoom" / "fixed"；非法值在 allowEmpty=true 时归空串，否则归 "zoom"。
//   EffectiveWindowMode: 文件夹显式覆写优先，否则回退全局 settings.windowMode。
std::wstring NormalizeWindowMode(const std::wstring& value, bool allowEmpty);
std::wstring EffectiveWindowMode(const Settings& settings, const FolderConfig& folder);
bool IsFixedWindowMode(const Settings& settings, const FolderConfig& folder);

// B6：配置级规范化（纯函数）——
//   · `folders` 为空 ⇒ 补一个默认文件夹（g-01）：
//       首次运行 / 对抗性输入 "空 folders" 都靠这一处收敛（KI-032 门禁 0 的第三类）；
//   · id 为空 ⇒ 按序号补 `g-NN`；id 重复 ⇒ 后者改号（避免多文件夹互相覆盖位置）；
//   · name 为空 ⇒ 补 `程序文件夹 N`。
void NormalizeAppConfig(AppConfig* app);

// 新建文件夹的 id / 名字（纯函数；产品与夹具共用同一实现）
std::wstring NextFolderId(const AppConfig& app);
std::wstring NextFolderName(const AppConfig& app);

// KI-299（2026-12-02）：按 id **重新定位**文件夹。
//   为什么必须有它：`folders` 是 std::vector，任何 push_back（新建文件夹）都可能让
//   `&folders[i]` 全部失效。重命名对话框是模态循环（GetMessageW 会派发全线程消息），
//   期间用户/管道完全可以新建文件夹 —— 模态前缓存的裸指针在回来后写入就是 UAF。
//   ⇒ 跨任何"会泵消息"的调用，只能留 id（值语义），回来后一律走这里重新解析。
//   找不到返回 nullptr：调用方必须如实处理，**禁止**回落"第一个"。
FolderConfig* FindFolderById(AppConfig& app, const std::wstring& id);

class ConfigStore {
 public:
  // 数据根：%APPDATA%\MacFolder\（D8）
  //   ⚠ `settings.portable` 在 B6 **只落盘不生效**（F13 缓议）：数据根仍恒为 %APPDATA%。
  //     要做便携模式必须同时改这里与 exe 同目录解析，属另立批次。
  static std::wstring DefaultRoot();

  // 读：文件不存在 → 返回默认（不算错误）；JSON 坏 → 返回 false 并在 err 里给位置。
  //   若调用方已**显式**设置过 `path`，Load 尊重它（夹具要能指向独立工作目录）。
  //   schema 1 → 2 迁移在 Load 内完成（先复制 `folders.json.bak-v1`），迁移后**不自动写盘**：
  //   写盘所有权留在调用方（main 在 allowSave 时才 SaveAtomic）。
  bool Load(std::wstring* err = nullptr);
  bool Save(std::wstring* err = nullptr) const;
  bool SaveAtomic(std::wstring* err = nullptr) const;
#ifdef MF_WITH_PROBES
  enum class SaveFault { None, Flush, Close };
  SaveFault saveFault = SaveFault::None;
#endif

  // B6：本次 Load 是否发生了 1→2 迁移（KI-032 的证据项）
  bool migratedFromV1() const { return migratedFromV1_; }
  // B7b-1（D73）：本次 Load 是否发生了 2→3 迁移（`theme:"auto"` → `dark` 的一次性归正）
  bool migratedFromV2() const { return migratedFromV2_; }
  // 迁移前的备份路径（未迁移时为空）
  std::wstring migrationBackupPath() const { return migrationBackupPath_; }

  FolderConfig* FindFolder(const std::wstring& id);
  // 空配置补默认文件夹（内部走 NormalizeAppConfig）
  FolderConfig& EnsurePrimaryFolder();

  static constexpr size_t kMaxConfigBytes = 1u << 20;

  AppConfig cfg;
  std::wstring path;  // 完整文件路径

 private:
  // 读取结果的**四态**（B1 复检修正）：
  //   原先用 bool，"读不到"与"不存在"同归 false → 不可读/超限的配置被当成首次运行，
  //   紧接着 Save 会用默认值覆盖用户配置（静默数据丢失）。
  enum class ReadResult { Ok, Missing, Empty, TooLarge, Unreadable };

  // 不叫 ReadFile：那是 Win32 API 名，会与 ::ReadFile 冲突（B1 实测踩过）
  ReadResult ReadFileText(std::wstring* out) const;

  // 真正的"临时文件 + 原子替换"实现（附录 C.2 红线⑤）
  bool WriteFileAtomic(const std::wstring& target, const std::string& utf8,
                       std::wstring* err) const;

  bool migratedFromV1_ = false;
  bool migratedFromV2_ = false;   // D73：theme 默认值归正（auto → dark）做过没有
  std::wstring migrationBackupPath_;
};

}  // namespace mf
