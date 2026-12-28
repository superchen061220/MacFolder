#requires -Version 7.0

# 自检脚本：对每张效果图的 URL 做 --dump-dom，读回样板自报的真实运行态

# 判定：主题是否生效、玻璃是否真的施加（backdropFilter 是否含 url(#...)）、面板尺寸是否等于公式值

# 另含【点击回归用例】：点 mini 图标必须能展开（v1/v2 曾因"重渲染删掉被点节点 + 误判外部点击"而失效）

# 用法：pwsh -NoProfile -File selftest-v2.ps1

# 覆盖用例：14 个 URL 用例（13 正 + 1 负向，P2-5）+ 1 组点击回归（KI-005）
# P3-4 观察项：过渡动画无法在 --dump-dom 下断言（无帧时序），需在 --screenshot 模式下人工/截图核验；不强制自动化断言

$ErrorActionPreference = 'Continue'

[Console]::OutputEncoding = [Text.Encoding]::UTF8



$root = Split-Path $PSScriptRoot -Parent   # 项目根（脚本在 design/ 下）

$html = Join-Path $PSScriptRoot 'MacFolder-UI样板-v2.html'



# 第三方库就位检查（样板靠它出折射；缺了会静默降级为模糊，必须显式报错）

$lib = Join-Path $root 'third_party\liquid-glass\liquid-glass.umd.min.js'

if (-not (Test-Path -LiteralPath $lib)) { Write-Output ("FAIL: 缺少第三方库 {0}" -f $lib); exit 1 }



$edge = @(

  'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',

  'C:\Program Files\Microsoft\Edge\Application\msedge.exe'

) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1

if (-not $edge) { Write-Output 'FAIL: 无 msedge.exe'; exit 1 }



$base = [System.Uri]::new((Resolve-Path -LiteralPath $html).Path).AbsoluteUri

# KI-012：临时目录/文件唯一化（并发互不覆盖），清理走 try/finally

$prof = Join-Path $env:TEMP ('mf-check-' + [guid]::NewGuid().ToString('N').Substring(0,8))

$dump  = Join-Path $env:TEMP ('mf-dom-' + [guid]::NewGuid().ToString('N').Substring(0,8) + '.txt')

$dumperr = $dump + '.err'



# 抓取样板运行态（CDP 方案）：Edge 156 已移除 --dump-dom 的 stdout 输出，故改为
# --remote-debugging-port + 轮询 /json 拿 page 的 title（样板自证 JSON 放在 title 尾部）。
# 用独立 user-data-dir 隔离常驻 Edge 主进程；每次调用独立端口，用完按 profile 清进程。
# KI-012：stderr 不再混入报告（旧方案 Edge 的 QQBrowser 提示曾污染 stdout）
function Dump-Dom {
  param([string]$Url, [int]$Budget = 4000, [string]$WantJson = '')
  $profileDir = Join-Path $prof ([guid]::NewGuid().ToString('N'))
  $portFile = Join-Path $profileDir 'DevToolsActivePort'
  $p = Start-Process -FilePath $edge -ArgumentList @(
    '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
    '--window-size=1440,900',
    ("--user-data-dir=" + [char]34 + $profileDir + [char]34), '--remote-debugging-port=0', $Url
  ) -PassThru -WindowStyle Hidden
  $title = ''
  try {
    $deadline = [DateTime]::UtcNow.AddSeconds(25)
    while ([DateTime]::UtcNow -lt $deadline) {
      Start-Sleep -Milliseconds 400
      try {
        $port = [int](Get-Content -LiteralPath $portFile -TotalCount 1 -ErrorAction Stop)
        if ($port -lt 1 -or $port -gt 65535) { continue }
        $tabs = Invoke-RestMethod ("http://127.0.0.1:{0}/json" -f $port) -TimeoutSec 2 }
      catch { continue }
      # 等待样板把自证 JSON 写入 title（静态 title 无 '| {'，避免抓到初始页）
      $page = @($tabs) | Where-Object { $_.type -eq 'page' -and $_.title -like 'MacFolder UI 样板*' -and $_.title -match '[|]\s*\{' } | Select-Object -First 1
      if ($null -ne $page -and $WantJson -ne '' -and $page.title -notmatch $WantJson) { $page = $null }
      if ($null -ne $page) { $title = [string]$page.title; break }
    }
  } finally {
    # 仅清理本次实例（按独立 profile 识别），不动用户常驻 Edge
    Get-CimInstance Win32_Process -Filter "Name='msedge.exe'" -ErrorAction SilentlyContinue |
      Where-Object { $_.CommandLine -and $_.CommandLine.Contains($profileDir) } |
      ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
  }
  return $title
}

# CDP /json 返回纯 title 文本（无 HTML 标签），锚点取 '| {JSON}' 尾部
$reTitle = '[|]\s*(\{.*\})$'




# KI-005：用例 7 → 13 个 URL（01-11 交付图 + 折射关闭对照 + 5x4 网格）；P2-5：+1 负向（?grid=constructor）共 14

# KI-004：14 项夹具。5x4 单页收为三行，3x3 多页始终三行，4x4 显示四行。

$cases = @(

  @{ n='01 收起态-深色';      q='?hud=0&pos=120,360';                            want=@{theme='dark'; glass='on'; grid='3x3'; cell=$null; probe='none';   size=@(0,0);     cols=$null} },

  @{ n='02 展开态-深色';      q='?state=expanded&hud=0&pos=120,300';              want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3} },

  @{ n='03 浅色4x4';          q='?state=expanded&grid=4x4&theme=light&hud=0&pos=120,220'; want=@{theme='light'; glass='on'; grid='4x4'; cell=14; probe='panel'; size=@(424,436); cols=4} },

  @{ n='04 规格标注';         q='?state=expanded&spec=1&pos=420,300';             want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3} },

  @{ n='05 空态';             q='?state=expanded&empty=1&hud=0&pos=120,300';      want=@{theme='dark'; glass='on'; grid='3x3'; cell=0;   probe='panel';   size=@(224,136); colsText='auto'} },

  @{ n='06 窗口覆盖';         q='?state=expanded&win=1&hud=0&pos=120,300';        want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3} },

  @{ n='07 目标丢失';         q='?state=expanded&missing=1&hud=0&pos=120,300';    want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3; missing=$true; missingCells=9} },

  @{ n='08 向右展开';         q='?state=expanded&expand=right&hud=0&pos=90,330';  want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3} },

  @{ n='09 设置面板';         q='?state=expanded&settings=1&hud=0&pos=90,300';    want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel';   size=@(324,336); cols=3; settings=$true; iorTxt='折射率 n = 1.42 · 边缘带 14 DIP'} },

  @{ n='10 玻璃控件';         q='?controls=1&hud=0&legend=0&pos=1180,250';        want=@{theme='dark'; glass='on'; grid='3x3'; cell=$null; probe='none'; size=@(0,0); cols=$null; controls=$true} },

  @{ n='11 材质对照';         q='?mat=1&hud=0&pos=1180,250';                      want=@{theme='dark'; glass='on'; grid='3x3'; cell=$null; probe='matB';  size=@(0,0); cols=$null; mat=$true} },

  @{ n='对照:折射关闭';       q='?state=expanded&glass=0&hud=0&pos=120,300';      want=@{theme='dark'; glass='off'; grid='3x3'; cell=9;  probe='off';    size=@(324,336); cols=3} },

  @{ n='5x4 单页三行';        q='?state=expanded&grid=5x4&hud=0&pos=120,200';     want=@{theme='dark'; glass='on'; grid='5x4'; cell=14; probe='panel';   size=@(524,336); cols=5} },

  @{ n='负向:非法grid';       q='?state=expanded&grid=constructor&hud=0&pos=120,300'; want=@{theme='dark'; glass='on'; grid='3x3'; cell=9; probe='panel'; size=@(324,336); cols=3} }

)



$bad = 0

try {

  # KI-012：空用例表/改名即失败（防"用例没了还全绿"）

  if ($cases.Count -lt 14) { Write-Output ("FAIL: 用例表应 14 条，实际 {0}" -f $cases.Count); $bad++ }



  foreach ($c in $cases) {

    $txt = Dump-Dom -Url ($base + $c.q)

    $m = [regex]::Match($txt, $reTitle)

    if (-not $m.Success) { Write-Output ("FAIL {0,-16} 取不到自证字段" -f $c.n); $bad++; continue }

    # KI-012：解析失败不得沿用上一条数据（ConvertFrom-Json 在 Continue 下是非终止错误）

    try { $j = $m.Groups[1].Value -replace '&quot;','"' -replace '&amp;','&' | ConvertFrom-Json }

    catch { $j = $null }

    if ($null -eq $j -or $null -eq $j.theme -or $null -eq $j.size -or $null -eq $j.gridCols -or $null -eq $j.errors) {

      Write-Output ("FAIL {0,-16} 自证字段缺失/解析失败" -f $c.n); $bad++; continue

    }

    $ok = @()

    $ok += ($(if ($j.theme -eq $c.want.theme) {'主题✓'} else {"主题✗(得到$($j.theme))"}))

    $ok += ($(if ($j.glass -eq ($c.want.glass -eq 'on')) {'玻璃✓'} else {"玻璃✗(得到$($j.glass))"}))

    if ($c.want.grid -ne $null) { $ok += ($(if ($j.grid -eq $c.want.grid) {"网格态✓($($j.grid))"} else {"网格态✗(得到$($j.grid) 期望$($c.want.grid))"})) }

    if ($j.glass) {

      if ($c.want.probe -eq 'panel') {

        $hasUrl = $j.panelInnerFilter -match 'url\(#?'

        $ok += ($(if ($hasUrl) {'面板折射✓'} else {"面板折射✗($($j.panelInnerFilter))"}))

      } elseif ($c.want.probe -eq 'matB') {

        $hasUrl = $j.matBInnerFilter -match 'url\(#?'

        $ok += ($(if ($hasUrl) {'对照卡折射✓'} else {"对照卡折射✗($($j.matBInnerFilter))"}))

        $ok += ($(if (($j.applied -join ',') -match 'matB') {'matB已施加✓'} else {'matB未施加✗'}))

      } else {

        # KI-012：收起态断言改真断言（此前是字面量"通过令牌"）——panel 隐藏时不得建面板玻璃

        $ok += ($(if (-not (($j.applied -join ',') -match 'panel')) {'收起态无面板玻璃✓'} else {"收起态误建面板玻璃✗($($j.applied -join ','))"}))

      }

    } else {

      $ok += ($(if ($j.panelInnerFilter -eq 'none' -or $j.panelInnerFilter -eq 'NO-INNER') {'无折射✓'} else {'无折射✗'}))

    }

    if ($c.want.cell -ne $null) { $ok += ($(if ($j.nCells -eq $c.want.cell) {"格数✓($($j.nCells))"} else {"格数✗(得到$($j.nCells) 期望$($c.want.cell))"})) }

    # KI-004：面板尺寸等式断言

    if ($c.want.size -ne $null) {

      $ok += ($(if ($j.size[0] -eq $c.want.size[0] -and $j.size[1] -eq $c.want.size[1]) {"尺寸✓($($j.size[0])x$($j.size[1]))"} else {"尺寸✗(得到$($j.size[0])x$($j.size[1]) 期望$($c.want.size[0])x$($c.want.size[1]))"}))

    }

    # KI-004：网格列数断言（gridTemplateColumns = repeat(N,92px)，空态 = auto）

    if ($c.want.colsText -ne $null) {

      $ok += ($(if ($j.gridCols -eq $c.want.colsText) {"网格✓($($j.gridCols))"} else {"网格✗(得到$($j.gridCols) 期望$($c.want.colsText))"}))

    } elseif ($c.want.cols -ne $null) {

      $wantCols = "repeat($($c.want.cols),92px)"

      $ok += ($(if (($j.gridCols -replace ' ','') -eq $wantCols) {"网格✓($($j.gridCols))"} else {"网格✗(得到$($j.gridCols) 期望$wantCols)"}))

    }

    # KI-005：v2 状态位断言（missing/settings/controls/mat）

    foreach ($k in @('missing','settings','controls','mat')) {

      if ($c.want.ContainsKey($k)) {

        $got = $j.$k

        $ok += ($(if ($got -eq $c.want[$k]) {"$k✓($got)"} else {"$k✗(得到$got 期望$($c.want[$k]))"}))

      }

    }
    # P2-6：missing 全局样式断言（所有 cell 都应带 missing 类）与滑块读数断言（#iorTxt 与 PRESETS 相符）

    if ($c.want.ContainsKey('missingCells')) {

      $got = $j.missingCells

      $ok += ($(if ($got -eq $c.want.missingCells) {"missingCells✓($got)"} else {"missingCells✗(得到$got 期望$($c.want.missingCells))"}))

    }

    if ($c.want.ContainsKey('iorTxt')) {

      $got = $j.iorTxt

      $ok += ($(if ($got -eq $c.want.iorTxt) {"iorTxt✓($got)"} else {"iorTxt✗(得到$got 期望$($c.want.iorTxt))"}))

    }

    $ok += ($(if ($j.errors.Count -eq 0) {'无异常✓'} else {"异常✗($($j.errors -join ';'))"}))

    $failed = ($ok -join ' ').Contains('✗')

    if ($failed) { $bad++ }

    Write-Output ("{0} {1,-16} {2}" -f ($(if($failed){'FAIL'}else{'OK  '})), $c.n, ($ok -join '  '))

    Write-Output ("     尺寸: panel={0}x{1} inner={2}x{3} | cols={4} | label={5} | tint={6} | innerBg={7}" -f `

        $j.size[0], $j.size[1], $j.panelBox[0], $j.panelBox[1], $j.gridCols, $j.label, $j.glassTint, $j.panelInnerBg)

    Write-Output ("     backend={0} applied=[{1}] bodyClass='{2}'" -f $j.backend, ($j.applied -join ','), $j.bodyClass)

  }

  # ---- 点击回归用例：探针内置在样板里（?clicktest=1），用合成 click 事件驱动 ----

  Write-Output ''

  Write-Output '--- 点击回归（点图标是否真能展开）---'

  $txt = Dump-Dom -Url ($base + '?clicktest=1&hud=0') -Budget 6000 -WantJson 'clickTest'

  $m = [regex]::Match($txt, $reTitle)

  if (-not $m.Success) {

    Write-Output 'FAIL 点击回归：取不到自证字段'; $bad++

  } else {

    try { $j = $m.Groups[1].Value -replace '&quot;','"' -replace '&amp;','&' | ConvertFrom-Json }

    catch { $j = $null }

    $ct = $j.clickTest

    if ($null -eq $ct -or $null -eq $ct.steps) {

      Write-Output 'FAIL 点击回归：样板未返回 clickTest（?clicktest=1 未生效）'; $bad++

    } else {

      # KI-002：断言步骤数（此前只打印不比较）

      if ($ct.steps.Count -lt 3) { Write-Output ("FAIL 点击回归：steps 应 >=3，实际 {0}" -f $ct.steps.Count); $bad++ }

      foreach ($s in $ct.steps) {

        $tag = if ($s.pass) { 'OK  ' } else { 'FAIL' }

        # KI-002：每个失败步骤都要累计 $bad（此前点击回归失败整体不退出）

        if (-not $s.pass) { $bad++ }

        Write-Output ("{0} {1,-26} after={2,-5} expect={3,-5} 被点节点仍在文档={4}" -f $tag, $s.name, $s.after, $s.expect, $s.targetConnected)

      }

      if (-not $ct.pass) { Write-Output 'FAIL 点击回归整体未通过'; $bad++ }

    }

  }

} finally {

  # KI-012：临时目录/文件必然清理（此前 $prof 清理不在 try/finally，dump 固定名且不清）

  Remove-Item $prof -Recurse -Force -ErrorAction SilentlyContinue

  Remove-Item $dump -Force -ErrorAction SilentlyContinue

  Remove-Item $dumperr -Force -ErrorAction SilentlyContinue

}



Write-Output ''

if ($bad -gt 0) { Write-Output ("自检失败项: {0}" -f $bad); exit 2 }

Write-Output '自检全部通过。'  # 14 用例 + 1 组点击回归（KI-005/P2-5）

