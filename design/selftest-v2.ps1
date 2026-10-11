#requires -Version 7.0
# 自检脚本：对每张效果图的 URL 做 --dump-dom，读回样板自报的真实运行态
# 判定：主题是否生效、玻璃是否真的施加（backdropFilter 是否含 url(#...)）、面板尺寸是否等于公式值
# 另含【点击回归用例】：点 mini 图标必须能展开（v1/v2 曾因"重渲染删掉被点节点 + 误判外部点击"而失效）
# 用法：pwsh -NoProfile -File selftest-v2.ps1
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
$prof = Join-Path $env:TEMP ('mf-check-' + [guid]::NewGuid().ToString('N').Substring(0,8))

# 抓取样板 DOM（用 Start-Process 重定向 stdout 为原始字节文件，再按 UTF-8 读回；
# 绕开 PowerShell 管道用控制台编码解码原生进程 stdout 的坑——本机 ACP=936(GBK)
# 会把 Edge 输出的 UTF-8 标题解成乱码，导致正则永不匹配）
function Dump-Dom {
  param([string]$Url, [int]$Budget = 4000)
  $dump = Join-Path $env:TEMP 'mf-dom.txt'
  if (Test-Path -LiteralPath $dump) { Remove-Item -LiteralPath $dump -Force }
  Start-Process -FilePath $edge -ArgumentList @(
    '--headless=new', '--disable-gpu', '--hide-scrollbars',
    "--virtual-time-budget=$Budget", '--window-size=1440,900',
    "--user-data-dir=$prof", '--dump-dom', $Url
  ) -RedirectStandardOutput $dump -Wait -NoNewWindow | Out-Null
  return [IO.File]::ReadAllText($dump, [Text.Encoding]::UTF8)
}

# 正则用 ASCII 锚点（| 和 JSON 花括号），不硬耦合中文标题——即便标题编码异常也能匹配
$reTitle = '<title>[^<]*\|\s*(\{.*?\})</title>'

# 抽查：刻意覆盖 深/浅主题、折射开/关、空态、4x4/5x4、规格、材质对照、控件条
$cases = @(
  @{ n='01 收起态-深色';      q='?hud=0&pos=120,360';                            want=@{theme='dark'; glass='on'; grid='3x3'; cell=$null; probe='none'} },
  @{ n='02 展开态-深色';      q='?state=expanded&hud=0&pos=120,300';              want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='panel'} },
  @{ n='03 浅色4x4';          q='?state=expanded&grid=4x4&theme=light&hud=0&pos=120,220'; want=@{theme='light'; glass='on'; grid='4x4'; cell=14; probe='panel'} },
  @{ n='05 空态';             q='?state=expanded&empty=1&hud=0&pos=120,300';      want=@{theme='dark'; glass='on'; grid='3x3'; cell=0;   probe='panel'} },
  @{ n='11 材质对照';         q='?mat=1&hud=0&pos=1180,250';                      want=@{theme='dark'; glass='on'; grid='3x3'; cell=9;   probe='matB'} },
  @{ n='对照:折射关闭';       q='?state=expanded&glass=0&hud=0&pos=120,300';      want=@{theme='dark'; glass='off'; grid='3x3'; cell=9;  probe='panel'} },
  @{ n='5x4 网格';            q='?state=expanded&grid=5x4&hud=0&pos=120,200';     want=@{theme='dark'; glass='on'; grid='5x4'; cell=14; probe='panel'} }
)

$bad = 0
foreach ($c in $cases) {
  $txt = Dump-Dom -Url ($base + $c.q)
  $m = [regex]::Match($txt, $reTitle)
  if (-not $m.Success) { Write-Output ("FAIL {0,-16} 取不到自证字段" -f $c.n); $bad++; continue }
  $j = $m.Groups[1].Value -replace '&quot;','"' -replace '&amp;','&' | ConvertFrom-Json
  $ok = @()
  $ok += ($(if ($j.theme -eq $c.want.theme) {'主题✓'} else {"主题✗(得到$($j.theme))"}))
  $ok += ($(if ($j.glass -eq ($c.want.glass -eq 'on')) {'玻璃✓'} else {"玻璃✗(得到$($j.glass))"}))
  if ($j.glass) {
    if ($c.want.probe -eq 'panel') {
      $hasUrl = $j.panelInnerFilter -match 'url\(#?'
      $ok += ($(if ($hasUrl) {'面板折射✓'} else {"面板折射✗($($j.panelInnerFilter))"}))
    } elseif ($c.want.probe -eq 'matB') {
      $hasUrl = $j.matBInnerFilter -match 'url\(#?'
      $ok += ($(if ($hasUrl) {'对照卡折射✓'} else {"对照卡折射✗($($j.matBInnerFilter))"}))
      $ok += ($(if (($j.applied -join ',') -match 'matB') {'matB已施加✓'} else {'matB未施加✗'}))
    } else {
      $ok += '收起态(无面板)✓'
    }
  } else {
    $ok += ($(if ($j.panelInnerFilter -eq 'none' -or $j.panelInnerFilter -eq 'NO-INNER') {'无折射✓'} else {'无折射✗'}))
  }
  if ($c.want.cell -ne $null) { $ok += ($(if ($j.nCells -eq $c.want.cell) {"格数✓($($j.nCells))"} else {"格数✗(得到$($j.nCells) 期望$($c.want.cell))"})) }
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
$txt = Dump-Dom -Url ($base + '?clicktest=1&hud=0') -Budget 6000
$m = [regex]::Match($txt, $reTitle)
if (-not $m.Success) {
  Write-Output 'FAIL 点击回归：取不到自证字段'; $bad++
} else {
  $j = $m.Groups[1].Value -replace '&quot;','"' -replace '&amp;','&' | ConvertFrom-Json
  $ct = $j.clickTest
  if (-not $ct) {
    Write-Output 'FAIL 点击回归：样板未返回 clickTest（?clicktest=1 未生效）'; $bad++
  } else {
    foreach ($s in $ct.steps) {
      $tag = if ($s.pass) { 'OK  ' } else { 'FAIL' }
      if (-not $s.pass) { $bad++ }
      Write-Output ("{0} {1,-26} after={2,-5} expect={3,-5} 被点节点仍在文档={4}" -f $tag, $s.name, $s.after, $s.expect, $s.targetConnected)
    }
    if (-not $ct.pass) { Write-Output 'FAIL 点击回归整体未通过' }
  }
}

Remove-Item $prof -Recurse -Force -ErrorAction SilentlyContinue
Write-Output ''
if ($bad -gt 0) { Write-Output ("自检失败项: {0}" -f $bad); exit 2 }
Write-Output '自检全部通过。'
