# tools/recheck · 独立复检夹具（独立于产品构建与门禁）

> 本目录同时承载 **B1 复检（2026-10-12）**、**B2′ 复检（2026-10-13）**、
> **B4j/B4k 复检（2026-10-15）** 与 **展开动画轮复检（2026-10-15）** 四轮独立复检的夹具。
> 各轮新增的**常驻**脚本见下方各节；一次性诊断脚本在结论落进 known-issues 后清理。

## 展开动画轮（ANIM 提交串）复检新增（2026-10-15 · 常驻，可重跑）

> **起因**：用户要求「对未复检改动进行复检」。上次独立复检（B4k，覆盖到 `dd109df`）之后，为"展开动画"
> 连续落了 **6 个提交**（`958203b`/`023328c`/`ecebba2`/`be568e0`/`3d21184`/`6c64b8f`），
> 它们**只跑过门禁"全绿"**，从未做过破坏性双向证明；而其中 D29 **删改了大量旧断言**（KI-118）、
> KI-116 **只靠目视发现**（无断言）、KI-119/KI-120 是两个真缺陷。

| 脚本 | 作用 | 门禁 0（可被反证）吗 |
|---|---|---|
| `anim-gate-proof.ps1` | **ANIM 轮双向证明**：控制组（必须全绿）+ **5 个破坏点**（KI-116/124 容器在场与唯一 ×2 / D29 居中 / KI-119 捕获转移路 / KI-120 收起起点缓存）→ 每个都必须报红且**指定断言**命中 → sha256 逐字节还原 → touch 重编译 → 必须回绿；另附**定序帧端点与收起/展开态基线逐字节对照** | 是（控制组 + 破坏 + 还原三段都验） |
| `compare-morph-container.py` | **KI-124 对照图**：把"修复前 / 修复后"同一批进度帧拼成四行（画面 ×2 + **alpha 通道** ×2）。⚠ 画面必须**垫浅灰底**再合成 —— 容器是半透明玻璃，贴在深色画布上**看不出来**（首版就因此两张图看起来一样） | 否（成像工具） |

```powershell
pwsh -NoProfile -File tools/recheck/anim-gate-proof.ps1     # 约 8–10 分钟
# 退出码：0 = 全部抓到且无缺口 · 1 = 证明通过但有覆盖缺口（须登记 known-issues） · 2 = 破坏未抓到或未回绿

# 对照图（先跑上面那支：before 取 ①-b 破坏那次的门禁产物目录，after 取控制组那次）
& $py -X utf8 tools/recheck/compare-morph-container.py `
    "$env:TEMP\mf-gate-animrc-p1b-test-widget" "$env:TEMP\mf-gate-animrc-ctl-test-widget" `
    docs/evidence/B7c-morph-container-fix-20261015.png 2
```

> **本轮抓到什么（详见 [known-issues §32/§33](../../docs/known-issues.md) 与
> [复检报告](../../docs/evidence/ANIM-recheck-report-20261015.md)）**：
> **KI-121** —— KI-116 的"形变期**单一连续容器**"修复**没有任何断言守护**（覆盖缺口）。补断言时**当场抓出**：
> **KI-124** —— 那处修复**本身就是错的**（抑制过头）：形变开头两帧 `edgeMin=0`、内容量 `4431→1611→26742`，
> 即"玻璃闪一下没了 + 内容塌到 1/10 再弹回"。修法 = 两趟画**同一个**容器几何（重合 ⇒ 归一权重合成后仍是一个）。
> 另：**KI-119 / KI-120 此前从未登记**（只在提交信息里出现编号），本轮补登记；
> **KI-122** = 本脚本首版自身缺陷（重定向文件句柄未释放 ⇒ "真的重编译"被读成假结论），已当场修。
>
> ⚠ 两条**实测判据**（今后别用错）：① 本机 MSVC 构建**不是逐字节可复现**的 —— 源码逐字节还原后重建，
> exe sha256 **仍会变**；所以"还原成功"只能靠**源码 sha256** 判、"确实重新链接"只能靠 **exe 哈希变化**判。
> ② 读 `Start-Process` 的重定向文件**必须重试**（退出≠句柄已释放），抄 `run-gate.ps1` 的 `Read-TextShared`。
> ③ **"容器是否唯一"不能用像素判**（对角线数亮点在单容器帧上也会给出 4~6 条）⇒ 用**接线判据**
> （`Renderer` 在真正绘制容器的调用处记录几何，探针读它）。

## B4j/B4k 复检新增（2026-10-15 · 常驻，可重跑）

> **起因**：用户要求「对之前未复检的改动进行复检」。提交 `2b2d1ab`（B4j）与 `dd109df`（B4k）
> 此前**只跑过门禁"全绿"，从未做破坏性双向证明** —— 而"只报绿"证明不了断言能抓到缺陷。

| 脚本 | 作用 | 门禁 0（可被反证）吗 |
|---|---|---|
| `b4k-gate-proof.ps1` | **B4j/B4k 双向证明**：3 个接线层破坏点（块尺寸硬编码 / 吸附格语义回退 / 标签不进包围盒）→ 必须报红 → sha256 逐字节还原 + touch → 必须回绿 | 是（破坏 + 还原两端都验） |
| `prove-weak-assert-fix.ps1` | **KI-102 修复有效性反证**：控制组（已修）vs 实验组（钩子改回读缓存）**单变量对照** —— 同样破坏下，接线断言必须一组报红、一组测不到 | 是（两组结果相反才算通过） |
| `verify-d24-centering.ps1` | **D24 真机像素复核**：从截屏量出块左缘，与"格内居中"理论值 `anchor + (格口−块)/2` 对比 | 是（偏回贴左上会被量出来） |
| `overlay-d24-compare.ps1` | **D24 对照图**：格口（黄）/ 修复前块位（品红）/ 修复后块位（绿）三框叠加，供人工复核 | 否（成像工具） |
| `verify-d25-fixed.ps1` | **D25 真机验证**：用窗口消息**走产品拖动路径**把挂件拖到工作区最左（`win.left ≈ −13`），截屏供人眼确认文字与块同竖直线（不注入系统级键鼠） | 是（靠人眼 + 上述断言共同判据） |

```powershell
pwsh -NoProfile -File tools/recheck/b4k-gate-proof.ps1        # 约 5–8 分钟
pwsh -NoProfile -File tools/recheck/prove-weak-assert-fix.ps1 # 约 4 分钟
pwsh -NoProfile -File tools/recheck/verify-d24-centering.ps1  # 真机像素复核
pwsh -NoProfile -File tools/recheck/verify-d25-fixed.ps1      # 真机拖到最左并截屏
```

> ⚠ 两者都会**临时修改产品源文件**并在结束时按 sha256 还原。若中途被强杀，用
> `git checkout -- src/ui/FolderWindow.cpp src/ui/FolderWindow.h src/ui/LayoutEngine.cpp` 复原。

> **本轮抓到什么（详见 [known-issues §22](../../docs/known-issues.md) 与
> [复检报告](../../docs/evidence/B4k-recheck-report-20261015.md)）**：
> **KI-102** —— 两个 test 钩子（`BlockSizeForTest` / `CollapsedSizeForTest`）**直接返回缓存成员**，
> 而产品走函数；产品路径被改坏而缓存未同步时二者**分叉**，于是"接线断言"报 OK 而产品实际已坏
> （属 KI-092「接线层零覆盖」同族第十一次）。已修为"走产品同路径"，并以单变量对照反证修复有效。


## B2′ 复检新增（2026-10-13 · 常驻，均可重跑）

| 脚本 | 作用 | 门禁 0（可被反证）吗 |
|---|---|---|
| `b2-recheck.ps1` | **B2′ 复检套件**：环境自检 · 门禁 0 负向证明 ×2 · 基线回归 · 全量重建 · B1/B2 自检 | 由 `prove-recheck-can-fail.ps1` 证明 |
| `prove-recheck-can-fail.ps1` | 证明**复检套件本身**两端可反证（控制组报绿 / 注入破坏必红） | 是（控制组+实验组两组都验） |
| `inspect-icon-png.ps1` | 图标 PNG **逐像素复核**（尺寸/不透明像素/颜色数）—— 补 b2-selftest 曾经"只查非 0 字节"的空白 | 是（全透明/单色/尺寸错都会红） |
| `verify-build-gate.ps1` | **KI-074 的常驻双向证明**：受控失败（独占锁 exe + 推新 `.obj` 使链接边变脏）必须 `[FAIL]`+exit≠0；正常必须 `[OK]`+exit=0 | 是（两侧都验） |

```powershell
pwsh -NoProfile -File tools/recheck/b2-recheck.ps1 -Label suite   # 全套（约 8 分钟）
pwsh -NoProfile -File tools/recheck/prove-recheck-can-fail.ps1    # 套件自身可反证（约 30 秒）
pwsh -NoProfile -File tools/recheck/inspect-icon-png.ps1          # 图标内容复核
pwsh -NoProfile -File tools/recheck/verify-build-gate.ps1         # 构建门禁双向证明
```

## 展开动画量测（2026-10-14 · 「展开过渡动画优化」轮产出，常驻可重跑）

> 三支**只读** Python 量测脚本，起因：用户要求优化展开过渡动画，需先把"它现在到底怎么动"
> 从**像素事实**里量出来（而不是读代码猜）。依赖 bundled Python + Pillow，**必须带 `-X utf8`**
> 否则中文输出乱码（本机 ACP=936）。

| 脚本 | 作用 | 它抓到了什么（实测） |
|---|---|---|
| `measure-easing.py` | 自研 cubic-bezier 求解（牛顿+二分）逐点复算，对比旧实现 | `cubic-bezier(.16,1,.3,1)` **无过冲**（y_max=1.000000）；与旧 `1-(1-t)^3` 最大差 **0.2658** @x≈0.18（≈80ms/300ms） |
| `measure-expand-frames.py` | 量三张定序截图的画布尺寸/包围盒/缩放倍率/缩放中心 | 动画中画布**已等于终态**（405×550）⇒ 窗口瞬跳、只缩放内容；缩放中心位移仅 (+0.0,+0.5)px ⇒ **绕面板中心**而非"由锚点生长" |
| `measure-expanded-icon-band.py` | 分带统计 alpha，查展开态图标带是否绘制 | 展开态图标带（0–120px）**alpha 全 0** ⇒ 与 UI-v4 §2.5「微预览保留显示」不符 |

```powershell
$py = 'C:\Users\19155\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
& $py -X utf8 tools/recheck/measure-easing.py
& $py -X utf8 tools/recheck/measure-expand-frames.py
& $py -X utf8 tools/recheck/measure-expanded-icon-band.py
```

> 相关缺陷登记：`docs/known-issues.md` §16（KI-085 缓动实现错误 / KI-089 锚点生长与微预览落差）。
> 证据：`docs/evidence/ANIM-expand-easing-*.log`。

> **构建门禁的两个历史坑（读脚本前先看，别再踩）**：
> ① `if errorlevel 1` 的语义是「**≥ 1**」——失败进程可能留下**负的** errorlevel（实测 `-1`），
> 于是判定永不触发（KI-074：构建失败仍报 `[OK]`）。必须"立刻取值 + 字符串比较"。
> ② 在 `cmd /c "A & echo %errorlevel%"` 里，`%errorlevel%` 在**整行解析时**就展开（拿到旧值），
> 且 `cmd /c "A & B"` 的进程退出码取**最后一条命令**的 —— 想测 A 的真实退出码，**只跑 A 并直接读进程退出码**。

## 这是什么（B1 轮）

2026-10-12 对 B1（首批工作）做**独立复检**时用的夹具与运行脚本。
`docs/evidence/B1-RECHECK-defects-*.log` / `B1-RECHECK-fixes-*.log` 的全部实测数据
都出自这里 —— **没有这批源码，那两份证据就不可复现**，所以按 D.2「证据可复现」要求归档进仓库。

## 为什么不并进产品构建

这些夹具**刻意 `#include` 仓库的真实源文件**（例如 `test-hdr.cpp` 直接
`#include "probe/DxgiCapture.cpp"`，以便调用其匿名命名空间里的 `ReadPixel`）——
测的是**真实编译产物里的那段代码**，不是另抄一份逻辑（另抄一份证明不了任何事）。
它们不是产品，也不该进 `add_executable(MacFolder)`。

## 用法

```bat
:: ① 独立重建产品（全新 build 目录，不碰仓库 build\）
cmd /c tools\recheck\build-recheck.cmd            :: 产物 %TEMP%\mf-recheck\build\bin\MacFolder.exe

:: ② 构建夹具
cmd /c tools\recheck\build-tests.cmd              :: 产物 %TEMP%\mf-recheck\build-tests\bin\test-*.exe

:: ③ 按需跑各夹具（全部只读 / 程序内驱动 / 不注入键鼠）
%TEMP%\mf-recheck\build-tests\bin\test-threadexit.exe   :: 证明「全局 std::thread 不 join → 退出码 0xC0000409」
%TEMP%\mf-recheck\build-tests\bin\test-hdr.exe          :: 证明「HDR 分支 R/B 通道」
%TEMP%\mf-recheck\build-tests\bin\test-mount.exe        :: 证明「挂载到桌面层会搬走窗口」
%TEMP%\mf-recheck\build-tests\bin\test-config.exe       :: 配置层对抗性输入（写到真实 %APPDATA%，跑完自行还原）
%TEMP%\mf-recheck\build-tests\bin\test-pixel.exe        :: 分层窗口可见性判据（品红 A/B，含置顶对照）
```

> ⚠ 只有 `test-config.exe` 会写真实的 `%APPDATA%\MacFolder\folders.json`，
> 它开头会覆盖、结束会覆盖 —— 跑之前请自行备份。

## 与产品门禁的关系

这些夹具**不进** `tools/regression.ps1`，也不替代门禁 0。
它们是"对归档结论做独立复核"用的证据工具；门禁脚本自身的可反证性由
`prove-gate-can-fail.ps1` / `prove-env-check-can-fail.ps1` 负责。

## 已知边界

* 部分夹具会在屏幕上短暂开窗（与产品探针同一纪律：小尺寸、短寿命、不注入输入）。
* `test-pixel.exe` 的品红判据对本机 HDR 桌面有效；换机器/换显示器需重标定。
* 证据文件与时间戳绑定，重跑数字会变 —— 复核看**结论**是否一致，不逐字节比数字。
