# MacFolder 补充审计（2026-12-20）

> **状态导引（2026-12-25 复核）**：本报告 **X-01～X-07 七项全部已完成代码修复**（KI-308～314，分述见下两节修复状态与 `known-issues.md` §107/§108），已从当前问题清单移出，本文件保留复现、独立夹具与负向证明细节作历史证据。X-06/X-07 的确定性失败注入负向证明缺口仍在 [当前审查报告与状态](current-status.md) REV-17 跟踪；其余当前问题亦以该文件为唯一现行清单。

> 问题：除已登记问题外，还能找到什么其他问题。
> 范围：当前工作区（含未提交改动）；只读源码 + 一个**临时独立夹具**（链接 `build\` 里的产品 `.obj`，不含 `main.cpp.obj` 与探针）在进程内调用产品同一路径。夹具不改产品代码、不注入真实键鼠。
> 基线：`docs/known-issues.md`（KI-001…KI-307）、`docs/MacFolder-排查与清理报告-20261220.md`、`docs/MacFolder-UI观感审计-20261207.md`。以下 7 条在写报告时均**未见登记**。
> 动态证据：[EXTRA-AUDIT-20261220-window-harness.log](evidence/EXTRA-AUDIT-20261220-window-harness.log)（夹具退出码 0）；夹具源：`tools/recheck/extra-audit-20261220-window.cpp`（编译方式见 §3）。

## 0. 摘要

| 编号 | 级别 | 位置 | 一句话结论 | 验证 |
|---|---|---|---|---|
| **X-01** | **P1** | `FolderWindow.cpp` `WM_LBUTTONDOWN` / `WM_MOUSEMOVE` | 从收起态图标发起真实鼠标拖动时，位移基准取的是**含投影边距的窗口左上角**而非锚点：120dpi 下鼠标右移 30px，锚点实际只右移 17px 并上跳 10px | **实测**（产品路径，SetShadowMarginDip(10)） |
| **X-02** | **P1** | `FolderWindow.cpp` `WM_DPICHANGED` → `WM_WINDOWPOSCHANGED` | DPI 变化消息里 `ApplyDpiForWindow()` 已重排完，随后处理器又按系统 suggested rect 移动窗口且未设 `selfMoving_`，锚点被覆写成 `suggested.left/top` | **实测**（合成 WM_DPICHANGED，实际 DPI 未变） |
| **X-03** | **P2** | `FolderWindow.cpp` `WM_CANCELMODE` | 拖图标被取消时只清 `drag_`，不释放捕获也不 `SyncCapture()` ⇒ 撤销拖动后窗口仍持有鼠标捕获 | **实测**（合成 WM_CANCELMODE；真实 Alt+Tab 触发未验） |
| **X-04** | **P1（数据引用）** | `FolderWindowB5.cpp::Undo` + `RestoreFromBackup`（KI-294 修复后的新降级） | 移除 owned 条目后若原路径被新拖入的同名文件占用，撤销「恢复失败」却仍把**旧条目**还原为健康状态；条目指向新文件、`missing=0`，旧内容只留在隐藏备份里 | **实测**（产品同一路径） |
| **X-05** | **P1（状态/告知不一致）** | `main.cpp::ApplySettingsChange`（KI-303 修复不完整） | 落盘失败时 `cfg.settings` 已被面板改成新值且不回滚：热键/自启实际未生效却提示"本次运行内生效"；之后任意一次落盘成功会把失败的值一并写入，与"重启后恢复原值"相反 | **代码路径确证**，未注入落盘失败做实测 |
| **X-06** | P3 | `FolderWindowB5.cpp::InvokeMenuItem` 的 `kMenuCopyPath` | 打开剪贴板 / GlobalAlloc / SetClipboardData 失败被忽略，仍记"复制路径"成功日志并返回 true；SetClipboardData 失败时 HGLOBAL 泄漏 | 代码确证 |
| **X-07** | P3 | `ConfigStore.cpp::WriteFileAtomic` | `FlushFileBuffers(h)` 与 `CloseHandle(h)` 返回值被忽略；刷盘失败仍继续替换目标文件，与"写全并落盘后才替换"的原子写承诺有缺口 | 代码确证 |

### 修复状态（2026-12-21）

用户指定只修第一部分（§1 动态复现的 X-01 ~ X-04），四条均已修复并登记为 KI-308 ~ KI-311（见 `docs/known-issues.md` §107）：

| 编号 | KI | 修复 | 验证 |
|---|---|---|---|
| **X-01** | **KI-308** | `WM_LBUTTONDOWN` 的 `drag_.startWin` 改用锚点 `lastPos_`（无锚点才回落窗口左上角） | `--test-widget` X-01：120dpi + 10 DIP 投影边距，真实消息右移 30px ⇒ 锚点增量 **(30,0)**（修复前实测 `(17,-10)`） |
| **X-02** | **KI-309** | `WM_DPICHANGED` 删除按 `suggested` 外框的第二次 `SetWindowPos`，只保留 `ApplyDpiForWindow()` 一条重排链 | `--test-widget` X-02：合成消息 `suggested=(135,155)` ⇒ 锚点保持 `(285,256)`（修复前被写成 `(135,155)`） |
| **X-03** | **KI-310** | `WM_CANCELMODE` 清 `drag_` 后调用 `SyncCapture()` 释放捕获；同时取消 `idrag_`（内部拖动） | `--test-widget` X-03：取消前 `captureHeld=1 / GetCapture==hwnd`，取消后 `0 / 0`（修复前仍 `1 / 1`） |
| **X-04** | **KI-311** | 撤销恢复 owned 副本前先检查目标路径是否被占用；被占用则**不应用 itemsAfter、不弹撤销栈、保留备份**，返回 false 并给出可重试提示。目标空闲但备份丢失仍走 KI-294 的 NeedFile 降级 | `--test-undo` X-04：占用时 `undo=false size=0 depth=1`、新文件仍是 `NEW-CONTENT`、备份仍在；移走占用文件后重试 ⇒ 恢复旧内容 `OLD-CONTENT`、备份被消费 |

- 新增断言：`--test-widget` 319 → **324**（+5），`--test-undo` 29 → **36**（+7）。
- 门禁 0（负向证明）：临时把 `FolderWindow.cpp` / `FolderWindowB5.cpp` 换回修复前版本（探针保持新版）重建后 —— `--test-widget` **checks=324 fail=3**（X-01/X-02/X-03 如期红）、`--test-undo` **checks=36 fail=5**（X-04 及其连带重试断言如期红）；换回修复后版本重建，两支全绿。
- 独立夹具复跑：[EXTRA-FIX-20261221-window-harness.log](evidence/EXTRA-FIX-20261221-window-harness.log) —— Test1 锚点 delta `(0,0)`、Test2 取消后 `captureIsWindow=0 captureHeld=0`、Test3 `undo=0 model n=0` 且备份仍在、Test4 拖动 +30px ⇒ 锚点 delta `(30,0)`；夹具 `exit=0`。
- X-05 ~ X-07 本轮**未修**，仍待排期。

### 修复状态（2026-12-22，第二部分）

用户拍板接续修 §2 的三条（X-05 ~ X-07），并对 X-05 选**一律回滚**语义。已修并登记为 **KI-312 ~ KI-314**（见 `docs/known-issues.md` §108）：

| 编号 | KI | 修复 | 验证 |
|---|---|---|---|
| **X-05** | **KI-312** | `Deps::onChanged` 由 `void` 改为 `bool`（返回是否落盘成功）；面板新增 `committed_` 快照，失败时整体回滚 `cfg.settings` 并重绘；`ApplySettingsChange` 落盘失败即 return false，**不做任何副作用**（含纯内存项），提示改为"本次改动已撤销，设置保持原值" | `--test-settings` 81 → **90**（+9）；负向证明：改回"忽略落盘结果、不回滚" ⇒ **8 条如期红、exit=2** |
| **X-06** | **KI-313** | 逐调用检查返回值：`OpenClipboard` 失败记 Warn 返回 false；`GlobalLock`/`SetClipboardData` 失败 `GlobalFree`；只有真成功才记成功日志并返回 true | `--test-undo` 36 → **40**（+4）；⚠ **负向证明不成立**（注入的 `OpenClipboard` 失败路径修前本就 return false，真正的 `GlobalAlloc`/`SetClipboardData` 失败分支无法确定性注入） |
| **X-07** | **KI-314** | `WriteFileAtomic` 检查 `FlushFileBuffers` / `CloseHandle` 返回值，任一失败即删临时文件并返回 false，不进入替换阶段 | `--test-config` 68 项复跑全绿（成功路径未回归）；⚠ 同样无确定性失败注入手段 |

**局限**：X-06 / X-07 缺负向证明；X-05 的失败注入是探针侧开关（`injectSaveFail`），未构造真实只读配置/满盘；产品路径未实机验证。

---

## 1. 动态复现的问题（X-01 ~ X-04，2026-12-21 已修复）

### X-01 真实鼠标拖动起步跳动：位移基准用了窗口左上角而不是锚点

**位置**：`src/ui/FolderWindow.cpp:3130-3136`（`WM_LBUTTONDOWN`）、`:3268-3292`（`WM_MOUSEMOVE`）。产品在 `src/main.cpp:530` 调 `widget->SetShadowMarginDip(10)`。

**根因**：收起态窗口矩形 = `InflateByShadow(layout_.widget)`，而 `lastPos_` 是**锚点**（吸附格口左上角），两者既差投影边距、又差收起方块相对锚点的居中偏移。`WM_LBUTTONDOWN` 里：

```cpp
RECT w = rect();            // ← 窗口外框（含 margin），不是锚点
drag_.startWin = POINT{w.left, w.top};
```

`WM_MOUSEMOVE` 里：

```cpp
POINT want{drag_.startWin.x + dx, drag_.startWin.y + dy};
const POINT tgt = ClampAnchorToWorkArea(want, iconPx, work);
lastPos_ = tgt;             // ← 把"窗口左上角 + 鼠标位移"直接当成新锚点
```

**实测**（探针夹具输出，120dpi，`SetShadowMarginDip(10)` 与产品一致）：

```
anchor=(475,384) window=(462,374)-(583,495) 121x121   windowMinusAnchor=(-13,-10)
after down: captureHeld=1
after move +30px: anchor=(492,374) deltaFromStart=(17,-10) expected=(30,0)
window moved by (17,-10)
```

→ 鼠标只右移 30px，窗口却向左跳 13px、向上跳 10px，位移变成 (17,−10)；之后整段拖动都带着这个常量偏差，松手吸附也按错误位置算。

**为什么已知问题与现有门禁没抓到**：KI-253/254 只处理了投影边距的渲染/命中；`DragBy()`（探针用，`FolderWindow.cpp:2180-2189`）用的是 `lastPos_` 作基准——**产品鼠标路径与探针路径不是同一份基准**，所以探针一直绿。KI-101 修的是探针拖拽换算，不是产品 `WM_MOUSEMOVE`。

**修法方向**：位移基准统一为锚点 `lastPos_`（或 `drag_.startWin` 直接取 `lastPos_`）；`want = lastPos_ + (curScreen - startScreen)`。补一条带 `SetShadowMarginDip(10)` 的真实消息路径断言：拖动 +30px 后锚点增量必须为 (+30,0)。

### X-02 `WM_DPICHANGED` 覆盖锚点（跨不同 DPI 显示器时位置漂移）

**位置**：`src/ui/FolderWindow.cpp:2889-2899`（处理器）、`:2877-2886`（`WM_WINDOWPOSCHANGED`）、`:2630-2682`（`ApplyDpiForWindow`）。

**根因**：处理器先调 `ApplyDpiForWindow()`（内部已重查格口、按新 DPI `SnapThenClamp(lastPos_)`、带 `selfMoving_` 守卫 `SetWindowPos` 并 `RelayoutAndRedraw()`），返回后却又：

```cpp
if (suggested) {
  SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, ..., SWP_NOZORDER | SWP_NOACTIVATE);
}
RelayoutAndRedraw();
```

这次 `SetWindowPos` 没有 `selfMoving_` 守卫。同步派发的 `WM_WINDOWPOSCHANGED` 判定 `!selfMoving_` 为真，把 `lastPos_` 覆写成 `suggested->left/top`（系统给的窗口外框左上角，不是锚点）。随后 `RelayoutAndRedraw()` 又以被污染的 `lastPos_` 当锚点，等于把"窗口左上角"当成了"桌面格口左上角"。

**实测**（合成 `WM_DPICHANGED`，`MAKEWPARAM(120,120)`，`suggested={300,220,...}`；因宿主屏真实 DPI 仍 120，`ApplyDpiForWindow` 保持原锚点不变，故任何锚点变化只可能来自该分支）：

```
with product shadow margin 10 DIP
initial anchor=(475,384) ... initial rect=(462,374)-(583,495) 121x121
after WM_DPICHANGED(suggested.left=300, top=220): anchor=(300,220) delta=(-175,-164)
after rect=(287,210)-(408,331) 121x121
```

**边界**：本机单屏，未做真实跨不同缩放显示器拖动；但污染机制是同步消息串，合成消息走的是产品同一处理器。已知 KI-260（设置窗缺 WM_DPICHANGED，已修）与 KI-261（无 WM_DISPLAYCHANGE）都不覆盖这条。

**修法方向**：事件里只让一条链改窗口矩形。可删掉处理器里多余的 `ApplyDpiForWindow()` 调用，只保留 `dpi_ = 新 DPI → 置 selfMoving_ → 按建议位置移动/重排一次`；或给 `suggested` 那次 `SetWindowPos` 加 `selfMoving_ = true/false` 守卫，并避免让 `WM_WINDOWPOSCHANGED` 把系统建议矩形写进锚点。锚点应按新 DPI 重新吸附，而不是取 `suggested.left/top`。

### X-03 `WM_CANCELMODE` 取消图标拖动但不释放鼠标捕获

**位置**：`src/ui/FolderWindow.cpp:3084-3091`，对照 `SyncCapture()` `:428-440` 与 `WM_CAPTURECHANGED` `:3386-3405`。

```cpp
case WM_CANCELMODE:
  if (drag_.active) {
    drag_.active = false;
    drag_.moved = false;
    Log::Info(...);
  }
  return 0;
```

`drag_.active = false` 后没有调用 `SyncCapture()`/`ReleaseCapture()`。由于处理器直接 `return 0` 也不交付 `DefWindowProc`，`captureHeld_` 仍为 true、系统捕获仍在窗口上。随后 `WM_LBUTTONUP` 的 `if (drag_.active)` 分支不会执行，也就没有机会走 `SyncCapture()`。

**实测**（合成 `WM_LBUTTONDOWN` 点图标中心 → 再投 `WM_CANCELMODE`）：

```
after LBUTTONDOWN on icon: captureIsWindow=1 captureHeld=1
after WM_CANCELMODE: captureIsWindow=1 captureHeld=1
```

**影响**：真实环境里 `WM_CANCELMODE` 由系统模态/取消模式触发（如拖动中弹出系统菜单、任务切换等）。若之后没有别的捕获转移，鼠标输入会继续送到已取消拖动的挂件；收起态没有展开态那套 `None→收起` 处理，用户会感觉鼠标"失灵/点哪都没反应"。真实 Alt+Tab 是否同时触发捕获转移未验，故列 P2。

**修法方向**：`WM_CANCELMODE` 清 `drag_` 后调用 `SyncCapture()`（它按 `drag_.active || captureFallback_` 决定是否真正释放）；若 `idrag_.active` 也应 `CancelInternalDrag()`；之后可继续返回 0。

### X-04 撤销「移除引用」时备份恢复失败：还原出的旧条目错误指向新文件

**位置**：`src/ui/FolderWindowB5.cpp:594-606`（KI-294 的 `copyRestoreFailed` 降级）、`:613-628`；`RestoreFromBackup` `:501-521`；`UndoStack.cpp:97-135`。

**时序**：

1. owned 条目 `owned\doc.txt` 被「移除引用」：原文件被改名为隐藏备份 `.doc.txt.b5bak-<pid>-<seq>`，模型删掉该条目，撤销栈压入 Remove。
2. 用户随后拖入另一个同名文件：`PlanOwnedCopyPath` 看到 `owned\doc.txt` 已空，于是**新文件合法地占用 `owned\doc.txt`**。
3. 按 Ctrl+Z：`PlanRemoveUndo` 因 `ownedBackupPath` 非空决定恢复旧副本；`RestoreFromBackup` 发现目标 `owned\doc.txt` 已存在，按 KI-223 的防覆盖保护**拒绝覆盖**，返回 false。
4. KI-294 的降级分支仍继续执行：`model_ = plan.itemsAfter` 把旧条目（`path = owned\doc.txt`、`ownedCopy=true`）放回，`RefreshMissing` 只看路径存在 ⇒ `missing=false`；`CommitPop()`、落盘、返回 true。

**实测**（夹具直接调用产品 `SetModel / InvokeMenuItem(kMenuRemoveRef) / Undo`，文件在 `%TEMP%`）：

```
model before remove: n=1 path0=...\mf-audit\run\owned-test\doc.txt
InvokeMenuItem(remove) returned 1; model n=0
undo returned 1
lastUndoMessage = 已撤销：条目已恢复，但 owned 副本恢复失败，请重新拖入该文件
model after undo: n=1
  item[0] missing=0 path=...\mf-audit\run\owned-test\doc.txt
content at restored entry path = NEW-CONTENT
hidden backup files left = 1
```

**影响**：面板里旧条目以**健康外观**回归，点击它启动/打开的是后来拖入的新文件，不是被移除的旧内容；提示叫用户"重新拖入"但条目已占着同名路径，再拖一份只会得到 `2-doc.txt` 或冲突结果。KI-294 修了"条目消失且文件没回来"，但新降级把"条目消失"换成了"条目指向错文件"；KI-223 的防覆盖保护本身正确，不该被绕过。

**修法方向**：文件恢复失败时不要把旧条目以健康状态放回。二选一：① 不应用 `itemsAfter`、不 `CommitPop`，按"文件动作失败，可重试"返回 false（保留备份与撤销记录）；② 若坚持"条目先回来"，则必须把还原的那个条目显式标 `missing=true`（不能靠 `RefreshMissing` 按路径猜，因为它会看到别人的新文件），并考虑给旧内容分配唯一的新 owned 路径从备份恢复，而不是复用被占用的路径。补一条"移除 → 新同名文件占用 → 撤销"断言：模型不得出现指向新文件的健康条目。

---

## 2. 代码路径确证的问题（X-05 ~ X-07）

### X-05 设置落盘失败的"生效/保存"语义仍自相矛盾（KI-303 修复的缺口）

**位置**：`src/main.cpp:623-683`；`src/ui/SettingsWindow.cpp:426-548`（`SetValue` 在回调前就地改写 `store->cfg.settings`）、`:551-566`（`SetHotkeyText` 同样先改内存）；`src/main.cpp:1000-1001`（退出再 `Persist`）。

**路径**：设置面板改值 → `SettingsWindow::SetValue` 直接把 `deps_.store->cfg.settings.<field>` 改成新值 → 调 `onChanged` → `ApplySettingsChange` 调 `Persist`。

`Persist` 失败时：

- **热键**（`main.cpp:630-637`）：`saved == false` ⇒ 跳过 `ReRegisterHotkey`。旧热键仍注册、新热键从未生效；面板却显示新热键（读的就是已被改掉的内存 cfg）。
- **自启**（`:638-644`）：`saved == false` ⇒ 跳过 `Autostart::SetEnabled`。HKCU Run 没动；面板开关却显示"开"。
- 末尾统一提示（`:673-682`）：`「what」本次运行内生效，但写入配置文件失败，重启后会恢复原值`。对热键/自启，前半句是假的（**本次运行内也没生效**）。
- **内存里的新值没有回滚**。只要之后任意一次 `Persist` 成功——移动挂件（`WM_LBUTTONUP`→持久化）、改条目、改别的设置、甚至正常退出时的 `SaveAllPositions` + `Persist("退出保存位置")`——就会把这次"失败"的 hotkey/autostart 一并写入磁盘。于是"重启后会恢复原值"也是假的：下一次启动会按新值注册热键 / `ApplyAutostart` 写注册表。若是配置损坏的只读降级态（`allowSave=false` 永久），则两次说法中"重启恢复原值"成立，但"本次生效"仍不成立，且面板显示与实际状态不一致。

**严重度**：P1（状态与告知不一致 + 失败后仍可能落盘；无实测，代码路径确定）。KI-303 只覆盖了"落盘失败时不写外部副作用"，未处理内存值继续存活。

**修法方向**：落盘失败时把本次字段回滚到修改前的值（并重绘面板），提示"未保存、未生效"；或把外部副作用与内存预览分开提交，失败则撤销预览且不参与后续落盘。提示文案按字段区分"仅内存项"与"需外部副作用项"，不能对热键/自启说"本次运行内生效"。

### X-06 复制路径：失败也报成功日志并返回 true，SetClipboardData 失败泄漏 HGLOBAL

**位置**：`src/ui/FolderWindowB5.cpp:876-893`。

```cpp
if (!OpenClipboard(hwnd_)) return false;
EmptyClipboard();
...
HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
if (g) {
  ... SetClipboardData(CF_UNICODETEXT, g);   // 返回值未检查
} else { GlobalFree(g); }
CloseClipboard();
Log::Info(L"B5 复制路径: " + before.path);
return true;                                // 即使没设进剪贴板/分配失败
```

**影响**：剪贴板被别的进程占用时 `OpenClipboard` 失败直接返回 false 且无提示；`GlobalAlloc` 失败或 `SetClipboardData` 失败时仍写成功日志并返回 true。按 Win32 契约，`SetClipboardData` 失败时内存所有权仍归调用方，`g` 必须 `GlobalFree`；此处只在 `GlobalAlloc` 失败分支 free，`SetClipboardData` 失败泄漏一个路径大小的 HGLOBAL（且每次还会先 `EmptyClipboard()` 清空用户原剪贴板——这是预期副作用，但失败无告知）。P3。

**修法方向**：逐调用检查返回值；`SetClipboardData` 失败时 `GlobalFree(g)`；只有真正成功才写成功日志并返回 true；失败给 `Log::Warn` 或气泡反馈。

### X-07 `WriteFileAtomic` 忽略 `FlushFileBuffers` / `CloseHandle` 的失败

**位置**：`src/config/ConfigStore.cpp:766-776`。

```cpp
BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
FlushFileBuffers(h);   // 返回值未检查
CloseHandle(h);
if (!ok || written != utf8.size()) { ... return false; }
```

**影响**：`FlushFileBuffers` 失败（磁盘满、I/O 错误、卷失效等）时代码仍把临时文件当作已落盘并继续 `ReplaceFileW`/`MoveFileEx` 替换正式配置。虽然 `WriteFile` 成功通常意味着数据进了系统缓存，但"写全 + Flush 成功才替换"正是红线⑤/原子写承诺的判据；目前这里只能证明"WriteFile 收下"，不能证明已持久化。若 Flush 失败但随后替换成功，断电后可能失去配置或得到非预期旧/新混合。P3（可靠性，非必现）。

**修法方向**：检查 `FlushFileBuffers(h)` 与 `CloseHandle(h)` 的返回值；任一失败则 `DeleteFileW(tmp)` 并返回 false，不进入替换阶段。现有 `--test-config` S6 只覆盖成功路径，建议增加失败注入（可用只读/满盘或可替换的测试钩子）。

---

## 3. 动态夹具说明与复现

- 证据日志：[evidence/EXTRA-AUDIT-20261220-window-harness.log](evidence/EXTRA-AUDIT-20261220-window-harness.log)（一次运行四组测试，夹具 `exit=0`）。
- 夹具源码：`tools/recheck/extra-audit-20261220-window.cpp`。它链接 `build/CMakeFiles/MacFolder.dir/src/**` 中除 `main.cpp.obj` 与 `probe/` 外的产品目标文件（35 个），所以调用的 `FolderWindow::Create/SetModel/InvokeMenuItem/Undo`、WndProc 分支与产品一致；不链接任何探针实现。
- 编译环境与 `tools/build-b1.cmd` 的回退探测相同：MSVC 14.52.37025 的 `cl.exe`、Windows SDK 10.0.26100.0 的 INCLUDE/LIB、`/std:c++20 /EHsc /MD /O2 /utf-8 /DUNICODE /D_UNICODE`；先 `/c` 编夹具，再 `link` 夹具 `.obj` + 产品 `.obj` 列表 + `d2d1 dwrite d3d11 dxgi dxguid dcomp dwmapi windowscodecs shell32 comctl32 advapi32 shlwapi ole32 dbghelp user32 gdi32 oleaut32 uuid comdlg32 psapi`。
- 局限：Test 1/4 用产品 `SetShadowMarginDip(10)` 复现 `CreateWidget` 的设置；Test 1/3 是**合成消息**（实际未切显示器 DPI / 未做真实 Alt+Tab），证明的是"消息进入产品处理器之后的确定性行为"，不等于已经在双屏不同缩放或真实系统模态下复现。
- 本轮未完成：`Renderer.cpp` 大改后的空态绘制、`Material/GlassShader/GpuGlass`、`CaptureService` 的深读（并行复核子任务因配额中止）。因此报告不声称"除此之外没有其他问题"。

## 4. 建议优先级

1. **X-01**（每次真人拖挂件都会发生的可见跳动，修一行基准 + 加真实消息路径断言）
2. **X-04**（撤销后条目指向新文件，数据引用错位；先决定"失败回滚"还是"标 missing"）
3. **X-02**（跨不同 DPI 显示器位置污染，删冗余 SetWindowPos 或补守卫）
4. **X-05**（落盘失败语义；回滚内存值或明确预览态）
5. **X-03 / X-06 / X-07**（捕获释放、剪贴板返回值、刷盘返回值）
