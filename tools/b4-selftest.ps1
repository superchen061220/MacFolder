#requires -Version 7.0
# B4 自检（切片 1：LayoutEngine + --test-layout）
# 用法：pwsh -NoProfile -File tools/b4-selftest.ps1
# 退出码：0 = 全过；2 = 有失败项
#
# 本脚本的两端可反证性（门禁 0）：
#   · 正向：--test-layout 必须 exit 0 且报告含「结论: pass」；
#   · 负向：--test-layout-break（探针内建的"故意用错期望值"模式）必须 exit ≠ 0
#     且报告含 FAIL —— 证明这套判定表**真的会红**，而不是永远绿。
#   ⚠ 教训（KI-053 同族）：函数内 `$bad++` 会变成局部变量，父作用域永远 0 → 必须 `$script:bad`。

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8

$root = Split-Path $PSScriptRoot -Parent
$exe  = Join-Path $root 'build\bin\MacFolder.exe'
$evDir = Join-Path $root 'docs\evidence'

if (-not (Test-Path -LiteralPath $exe)) { Write-Output "FAIL 找不到 exe: $exe"; exit 2 }

$script:bad = 0
function Check([string]$name, [bool]$cond, [string]$detail = '') {
  if ($cond) { Write-Output ("OK   {0,-52} {1}" -f $name, $detail) }
  else { $script:bad++; Write-Output ("FAIL {0,-52} {1}" -f $name, $detail) }
}

function RunProbe([string[]]$argv) {
  # GUI 子系统的 exe：仍用 Start-Process + 重定向（不要走管道，ACP=936 会乱码）；
  # 且**不用 -Wait**（KI-073：会等后代进程），只等直接子进程 + 硬超时。
  $o = Join-Path $env:TEMP ('mf-b4-out-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.txt')
  $e = Join-Path $env:TEMP ('mf-b4-err-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.txt')
  $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  $dl = (Get-Date).AddSeconds(180)
  while (-not $p.HasExited -and (Get-Date) -lt $dl) { Start-Sleep -Milliseconds 200 }
  if (-not $p.HasExited) { try { $p.Kill($true) } catch { }; Remove-Item $o, $e -Force -ErrorAction SilentlyContinue; return 124 }
  Remove-Item $o, $e -Force -ErrorAction SilentlyContinue
  return $p.ExitCode
}

Write-Output '--- B4 自检（切片 1：几何/分页/DPI/边缘避让） ---'

# ---------- ① 正向：判定表必须 pass ----------
$okDir = Join-Path $evDir 'B4-layout-out'
$rc = RunProbe @(('--test-layout=' + $okDir))
Check '正常模式 exit=0' ($rc -eq 0) "exit=$rc"
$rep = Join-Path $okDir 'layout-report.txt'
Check '报告文件已生成' (Test-Path -LiteralPath $rep) $rep
if (Test-Path -LiteralPath $rep) {
  $t = [IO.File]::ReadAllText($rep, [Text.Encoding]::UTF8)

  # 汇总行必须自洽：fail=0 且结论 pass
  $sum = [regex]::Matches($t, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Check '汇总行存在且 fail=0' ($null -ne $sum -and $sum.Groups[2].Value -eq '0') $sum.Value
  $checks = if ($sum) { [int]$sum.Groups[1].Value } else { 0 }
  Check '断言数 ≥ 25（防"表被截断"）' ($checks -ge 25) "checks=$checks"
  # ↑ 25 是 B4 切片 1 的历史下界（保守）；B4i 之后另有更贴近当前实测的下界断言（见下方 ≥38）
  Check '结论为 pass' ($t -match '结论: pass') ''

  # 契约值必须**逐字出现**在报告里（不是"看起来对"）
  foreach ($needle in @('324x336', '424x436', '524x436', '224x136', '324x440', '428x336',
                        '405x420', '486x504', '648x672')) {
    Check ("契约值出现: " + $needle) ($t -match [regex]::Escape($needle)) ''
  }
  Check '翻转边界两侧都测到（352 不翻 / 351 翻）' (($t -match '空间恰好 352 → 不翻转') -and ($t -match '空间 351（少 1px）→ 翻转为向上')) ''
  Check '避让矩阵 30 用例、越界 0' ($t -match '用例=30 越界=0') ''
  Check '避让矩阵 30 用例、遮挡 0' ($t -match '用例=30 遮挡=0') ''
  # ↓ B4i（v7 新增 · 验收 A25）：吸附判定表必须真的在跑，且两类断言都在
  #   （列进来是为了让"表被截断/断言被删"也能被发现，而不只是数总数）
  Check '吸附：格点对齐断言出现' ($t -match 'B4i 桌面网格吸附') ''
  Check '吸附：枚举 30 组格点误差 0' ($t -match '枚举 30 组：吸附结果全部落在格点上（误差 0px）\s+偏离格点=0/30') ''
  Check '吸附：枚举 30 组完整可见' ($t -match '枚举 30 组：吸附后图标全部完整可见\s+越界=0/30') ''
  Check '吸附：step=0 回退分支已断言' ($t -match 'step=0 → 原样返回（不做任何吸附）') ''
  Check '吸附：工作区<图标 退化分支已断言' ($t -match '工作区 < 图标 → 返回工作区左上角') ''
  Check '吸附：横纵步长不等时分别吸附' ($t -match '步长不等 \(95x128\) 时横纵分别吸附') ''
  Check '断言数 ≥ 38（B4i 吸附断言已入表）' ($checks -ge 38) "checks=$checks"
  Check '内建负向自证已报红' ($t -match '负向自证：错误期望值确实被判红\s+已报红') ''
  # ⚠ 不能断言"报告里没有任何 FAIL 行"：报告里**本来就有**一条 FAIL —— 那是探针内建负向自证的
  #   故意错误（`FAIL [自证] 3x3 面板宽 = 999`），它必须存在。正确断言 = 除自证行外零 FAIL。
  #   （首次运行实测踩到：把"夹具该有的红"当成产品缺陷，与"永远绿的夹具"是同一个错误的两面。）
  $realFail = @($t -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  Check '无 FAIL 行（自证行除外）' ($realFail.Count -eq 0) "非自证 FAIL=$($realFail.Count)"

  # 诚实性：单屏时必须留下"未测"，不得悄悄省略
  if ($t -match '显示器数量=1') {
    Check '单屏时明写"多屏边界未测"' ($t -match '本机仅 1 个显示器 → \*\*未测\*\*') ''
  }
  if ($t -match '扣减\(左/上/右/下\)=0/0/0/0') {
    Check '任务栏自动隐藏时如实记录（rcWork==rcMonitor）' ($t -match 'work=\(0,0\)-\(1920,1200\)') ''
  }
}

# ---------- ② 负向：故意破坏模式必须变红 ----------
$brkDir = Join-Path $evDir 'B4-layout-break-out'
$rc2 = RunProbe @(('--test-layout=' + $brkDir), '--test-layout-break')
Check '破坏模式 exit≠0（门禁真的会红）' ($rc2 -ne 0) "exit=$rc2"
$rep2 = Join-Path $brkDir 'layout-report.txt'
if (Test-Path -LiteralPath $rep2) {
  $t2 = [IO.File]::ReadAllText($rep2, [Text.Encoding]::UTF8)
  Check '破坏模式报告含 FAIL 行' ($t2 -match '(?m)^FAIL ') ''
  Check '破坏模式结论为 fail' ($t2 -match '结论: fail') ''
} else {
  $script:bad++
  Write-Output 'FAIL 破坏模式报告缺失（负向证明不成立）'
}

# ---------- ③ 渲染器像素自证（B4 切片 2）----------
# 渲染到内存 + 断言像素，**不抓屏**（故与附录 C.2 红线①无冲突）
$rDir = Join-Path $evDir 'B4-render-out'
$rc3 = RunProbe @(('--test-render=' + $rDir))
Check '渲染自证 exit=0' ($rc3 -eq 0) "exit=$rc3"
$rrep = Join-Path $rDir 'render-report.txt'
if (Test-Path -LiteralPath $rrep) {
  $rt = [IO.File]::ReadAllText($rrep, [Text.Encoding]::UTF8)
  $rsum = [regex]::Matches($rt, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Check '渲染汇总 fail=0' ($null -ne $rsum -and $rsum.Groups[2].Value -eq '0') $rsum.Value
  Check '渲染断言数 ≥ 40' ($null -ne $rsum -and [int]$rsum.Groups[1].Value -ge 40) $rsum.Value
  Check '渲染结论 pass' ($rt -match '结论: pass') ''
  # 关键像素事实必须逐条出现（不是"看起来画了"）
  foreach ($needle in @('面板左上角透明（圆角生效）', '首格图标有真实内容', '名称带画上了文字',
                        '失效徽标 #ffb020 出现', '微预览区有真实内容', '`9+` 角标出现',
                        '空态虚线比面板内部更亮', '圆角内侧不透明',
                        # ↓ 2026-10-14 复检新增：A6 的 DPI 落屏判据（此前只有 96/192 两档）
                        'DPI 缩放：面板物理宽 = PanelWidthDip × dpi/96',
                        'DPI 缩放：面板物理高 = PanelHeightDip × dpi/96',
                        'DPI 缩放：格子物理边长 = 92 DIP × dpi/96')) {
    Check ("渲染断言出现: " + $needle) ($rt -match [regex]::Escape($needle)) ''
  }
  # A6 三档 DPI 必须**各自**出现在报告里（缺一档就是"矩阵被裁"）
  foreach ($d in @('3x3@120dpi(125%)', '3x3@144dpi(150%)', '3x3@192dpi(200%)')) {
    Check ("A6 DPI 档位出现: " + $d) ($rt -match [regex]::Escape($d)) ''
  }
  $rFail = @($rt -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  Check '渲染无 FAIL 行（自证行除外）' ($rFail.Count -eq 0) "非自证 FAIL=$($rFail.Count)"
  # 六种状态各自的 PNG 必须真的落盘（否则"自证"只是文本）
  foreach ($png in @('收起态(12项).png', '3x3(9项).png', '4x4(16项).png', '5x4(20项).png', '空态.png',
                     '3x3@120dpi(125%).png', '3x3@144dpi(150%).png', '3x3@192dpi(200%).png')) {
    $f = Join-Path $rDir $png
    Check ("渲染 PNG 落盘: " + $png) ((Test-Path -LiteralPath $f) -and ((Get-Item -LiteralPath $f).Length -gt 1000)) ''
  }
} else {
  $script:bad++
  Write-Output 'FAIL 渲染报告缺失'
}

# 渲染的负向证明（门禁 0）
$rbrkDir = Join-Path $evDir 'B4-render-break-out'
$rc4 = RunProbe @(('--test-render=' + $rbrkDir), '--test-render-break')
Check '渲染破坏模式 exit≠0（门禁真的会红）' ($rc4 -ne 0) "exit=$rc4"
$rrep2 = Join-Path $rbrkDir 'render-report.txt'
if (Test-Path -LiteralPath $rrep2) {
  $rt2 = [IO.File]::ReadAllText($rrep2, [Text.Encoding]::UTF8)
  Check '渲染破坏模式报告含 FAIL' ($rt2 -match '(?m)^FAIL ') ''
  Check '渲染破坏模式结论 fail' ($rt2 -match '结论: fail') ''
} else {
  $script:bad++
  Write-Output 'FAIL 渲染破坏模式报告缺失'
}

# ---------- ④ 真窗口集成自证（B4 切片 3/4）----------
# 会在屏幕上短暂开窗（几秒、自动关闭、小尺寸）—— 属产品自身窗口，符合附录 C 第 5 条。
$wDir = Join-Path $evDir 'B4-widget-out'
$rc5 = RunProbe @(('--test-widget=' + $wDir))
Check '真窗口集成自证 exit=0' ($rc5 -eq 0) "exit=$rc5"
$wrep = Join-Path $wDir 'widget-report.txt'
if (Test-Path -LiteralPath $wrep) {
  $wt = [IO.File]::ReadAllText($wrep, [Text.Encoding]::UTF8)
  $wsum = [regex]::Matches($wt, 'checks=(\d+) fail=(\d+)') | Select-Object -Last 1
  Check '集成汇总 fail=0' ($null -ne $wsum -and $wsum.Groups[2].Value -eq '0') $wsum.Value
  Check '集成断言数 ≥ 35' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 35) $wsum.Value
  # ↑ 35 是历史下界（保守）；B4i 之后另有更贴近当前实测的下界（见下方 ≥120）
  Check '集成断言数 ≥ 120（B4i 接线断言已入表）' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 120) $wsum.Value
  Check '集成断言数 ≥ 124（B4j 尺寸源接线断言已入表）' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 124) $wsum.Value
  Check '集成断言数 ≥ 141（B4k 块/标签接线断言已入表）' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 141) $wsum.Value
  Check '集成断言数 ≥ 147（D24 居中回归断言已入表）' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 147) $wsum.Value
  Check '集成断言数 ≥ 153（D25 标签对齐断言已入表）' ($null -ne $wsum -and [int]$wsum.Groups[1].Value -ge 153) $wsum.Value
  Check '集成结论 pass' ($wt -match '结论: pass') ''
  foreach ($needle in @('收起态包围盒 = 块 ∪ 标签（B4k 公式）', '块尺寸 = 注入的图形规格（48 DIP）',
                        # ↓ D24（用户实测「应该吸附在网格中间而不是右上」）回归断言 ——
                        #   存在的理由：首版把块画在格口左上角（左留白 0）被用户当场发现；
                        #   实测真实 .lnk 图标为「水平居中（左留白=(格口−块)/2）+ 上留白」。
                        '块在格口内水平居中（左留白 = (格口−块)/2）',
                        '块在格口内纵向留白 = kCollapsedTopPadDip（不贴顶也不居中）',
                        '块右缘不越出格口（居中后仍整格内）',
                        # ↓ D25（用户实测「在最左侧会出现这种情况」+「把文字固定位置」）回归断言
                        '标签中心 == 块中心（不因靠边夹取而偏移）',
                        '贴左时标签中心 == 块中心（恒等式，任何 anchor.x 都成立）',
                        '贴左时标签矩形未被夹取（左缘 < 块左缘）',
                        '超长名字不溢出标签右缘（已按末尾省略号截断）',
                        '展开态窗口 = 包围盒 324x440', '展开态锚点未动',
                        '命中：条目格', '命中：面板空白', '未命中：窗口外',
                        '窗口未被搬到 (0,0)（KI-055 回归）',
                        '动画结束后不再出帧', '动画期间持续出帧',
                        '翻到越界页被收窄',
                        '动画在合理时间内结束', '动画期间持续出帧', '动画结束后不再出帧',
                        '键盘 3 → 启动当前页第 3 项', 'Enter → 启动聚焦项',
                        '非 1-9/Enter 键不触发启动', 'Esc → 收起',
                        '定序截图 3 张全部落盘', '展开完成 PNG 明显大于收起态',
                        '动画中 PNG 介于收起与展开之间',
                        '贴底时翻转为向上（flip=DownToUp）', '翻转后锚点仍在用户放置处',
                        '顶部时不翻转（flip=None）', '贴右时面板仍完整可见（clamp 生效）',
                        # ↓ 2026-10-14 复检新增（4 个真实缺陷的回归断言）——
                        #   列进来是为了让"表被截断/断言被删"也能被发现，而不只是数总数。
                        'SetItems({}) 立即重排：layout 进入空态',
                        'SetItems({}) 立即重排：窗口尺寸 == 空态包围盒',
                        'SetItems(21) 立即重排：非空态且 pageCount=2',
                        'SetGrid(3x3) 立即重排：面板宽 = 324 DIP',
                        'SetGrid(4x4) 立即重排：窗口变宽',
                        'SetExpandDir(Right) 生效（不再是硬编码 Down）',
                        'right 方向：面板在图标右侧（不遮挡、不压在图标上）',
                        'right 方向：面板完整可见',
                        '切回 down 方向：面板回到图标下方',
                        '面板外点击收起：WM_KILLFOCUS → 收起',
                        '面板外点击收起：WM_ACTIVATE(WA_INACTIVE) → 收起',
                        '面板外点击收起：收起态失活为无操作（幂等）',
                        '面板外点击收起：激活/获得焦点不收起（负向）',
                        # ↓ 2026-10-14 第二次修正（用户实测"点别处不收起"）新增的三条：
                        #   旧断言用 PostMessage 直接投递就算通过 = 假绿夹具（绕过了真实激活状态机）。
                        #   新断言先查"真实前置条件"（真激活 或 持有捕获），再驱动 SetCapture 兜底路径。
                        '展开后交互前置条件成立（真激活 或 持有捕获）',
                        '兜底模式：确实持有鼠标捕获',
                        '面板外点击收起：捕获转移 → 收起（SetCapture 路径，不依赖激活）',
                        # ↓ 键盘同根因（无焦点 ⇒ 收不到 WM_KEYDOWN）：前置条件 + 真实消息路径
                        '键盘前置条件：展开后有焦点（否则 WM_KEYDOWN 永不送达）',
                        '键盘真实消息路径：WM_KEYDOWN(''4'') → 第 4 项',
                        '键盘真实消息路径：WM_KEYDOWN(Esc) → 收起',
                        # ↓ B4i（v7 新增 · 验收 A25）**接线层**断言 ——
                        #   存在的理由：门禁 0 双向证明实测证明"删掉松手吸附后，此前所有拖动断言仍全绿"
                        #   （它们只测位置变没变，不测是否落在格点上）。列进来是为了让"这几条被删掉"
                        #   本身就能被门禁发现，而不是要等到下一次门禁 0 才暴露。
                        'B4i 桌面网格吸附（接线层：真实消息路径拖动 → 松手落点必须是格点）',
                        '拖动中自由跟手（未吸附，位置不是格点）',
                        '松手后锚点落在格点上（误差 0px）',
                        '松手落点 == 产品吸附函数的结果（接线已接上）',
                        '吸附后图标仍完整可见（不越工作区）',
                        '吸附确实移动了位置（不是原样留在拖动落点）',
                        '吸附幂等（已在格点上再吸附不动）',
                        # ↓ B4j（2026-10-15，用户需求"初始大小=桌面图标大小"）接线断言 ——
                        #   B4k 起格口只做吸附基准（块 = 图形尺寸）；断言名相应收窄。
                        'B4j 吸附格口尺寸源（桌面格口接线）',
                        '吸附格口 == 格口查询值（接线已接上）',
                        '尺寸来源标记 fromShell=1（不是回退常量巧合）',
                        # ↓ B4k（2026-10-15 第二次需求"再小一点 + 底部自定义名字"）接线断言 ——
                        #   块 = 桌面图标图形（注册表 IconSize）；标签 = config.label。
                        'B4k 块尺寸源（桌面图标图形接线）',
                        '块尺寸 == 图形查询值（接线已接上）',
                        '标签矩形在块正下方（gap=4 DIP）',
                        '清空标签后收起包围盒 = 块尺寸',
                        '恢复默认标签后包围盒复原')) {
    Check ("集成断言出现: " + $needle) ($wt -match [regex]::Escape($needle)) ''
  }
  $wFail = @($wt -split "`r?`n" | Where-Object { $_ -match '^FAIL ' -and $_ -notmatch '\[自证\]' })
  Check '集成无 FAIL 行（自证行除外）' ($wFail.Count -eq 0) "非自证 FAIL=$($wFail.Count)"
} else {
  $script:bad++
  Write-Output 'FAIL 集成报告缺失'
}

Write-Output ''
if ($script:bad -eq 0) { Write-Output 'B4 自检（切片 1/2/3）全部通过。'; exit 0 }
Write-Output ("B4 自检失败 {0} 项。" -f $script:bad)
exit 2
