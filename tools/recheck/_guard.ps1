 tools/recheck/_guard.ps1
# 2026-10-30（KI-271）· 破坏性复检脚本的共用守卫
#
# 为什么需要：d*-gate-proof.ps1 这类脚本会**直接改写产品源码**（注入 `if (false && ...)`），
#   再构建、跑门禁、然后还原。而还原是**线性执行**的 —— 实测 d46-gate-proof.ps1 全文
#   `finally` 0 处 ⇒ Ctrl+C / 构建失败 / 断言抛异常都会把源码留在**破坏态**。
#
# 本守卫不接管还原（那要改 15 个脚本的主体，风险比收益大），只做两件确定有效的事：
#   ① 启动断言：工作区必须**干净**。有未提交改动时拒绝注入 —— 这样中断留下的破坏态
#      不会覆盖任何人的工作，恢复只需一行 `git checkout -- <文件>`。
#   ② 打印恢复命令，让被中断的人知道怎么回去。

function Assert-CleanWorkTree {
  param([switch]$AllowDirty)

  $root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools/recheck → 项目根
  Push-Location $root
  try {
    $dirty = @(git status --porcelain 2>$null)
  } finally {
    Pop-Location
  }

  if ($dirty.Count -eq 0) {
    Write-Host '[guard] 工作区干净：允许注入破坏' -ForegroundColor DarkGray
    return
  }
  if ($AllowDirty) {
    Write-Host ("[guard] 工作区有 $($dirty.Count) 项未提交改动（-AllowDirty 已指定，继续）") -ForegroundColor Yellow
    return
  }

  Write-Host ("[guard] 拒绝运行：工作区有 $($dirty.Count) 项未提交改动") -ForegroundColor Red
  $dirty | Select-Object -First 10 | ForEach-Object { Write-Host ('        ' + $_) }
  Write-Host '        本脚本会改写产品源码再还原。启动时是脏的，中断后你将无法区分' -ForegroundColor Red
  Write-Host '        "脚本留下的破坏" 与 "你自己的改动"。请先提交或 stash，再重跑。' -ForegroundColor Red
  exit 9
}

function Show-RestoreHint {
  param([string[]]$Files = @())
  $list = if ($Files.Count -gt 0) { $Files -join ' ' } else { '.' }
  Write-Host ''
  Write-Host '[guard] 若本脚本被中断，源码可能仍在破坏态。恢复：' -ForegroundColor Yellow
  Write-Host ('        git checkout -- ' + $list) -ForegroundColor Yellow
}
