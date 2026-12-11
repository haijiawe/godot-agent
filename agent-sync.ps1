param(
    [ValidateSet('check', 'pull', 'push')]
    [string]$Action = 'check',

    [string]$AgentRepo = 'E:\GitHub\我的项目\godot-agent-v2-wt',

    [string]$Engine = $PSScriptRoot,

    # Required for pull/push when the two trees differ. Mirroring can delete
    # files on the destination.
    [switch]$Force,

    # When pushing, commit only engine/modules/agent in the Agent repository.
    [switch]$Commit
)

$ErrorActionPreference = 'Stop'
$source = Join-Path $AgentRepo 'engine\modules\agent'
$target = Join-Path $Engine 'modules\agent'

function Write-Step([string]$Text) {
    Write-Host "==> $Text" -ForegroundColor Cyan
}

function Get-RelativeMap([string]$Root) {
    $map = @{}
    if (-not (Test-Path -LiteralPath $Root)) {
        throw "目录不存在：$Root"
    }
    $files = Get-ChildItem -LiteralPath $Root -Recurse -File -Force -ErrorAction SilentlyContinue |
        Where-Object {
            $relative = [System.IO.Path]::GetRelativePath($Root, $_.FullName).Replace('\', '/')
            $relative -notmatch '(^|/)(\.git|\.godot|__pycache__|\.pytest_cache|\.mypy_cache)(/|$)' -and
            $_.Extension -notin @('.pyc', '.pyo')
        }
    foreach ($file in $files) {
        $relative = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
        $map[$relative] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    return $map
}

function Compare-Trees {
    if (-not (Test-Path -LiteralPath $source)) {
        throw "Agent 源模块不存在：$source（检查 -AgentRepo）"
    }
    if (-not (Test-Path -LiteralPath $target)) {
        throw "引擎模块不存在：$target"
    }
    Write-Step '比较 Agent 源仓与引擎模块'
    $left = Get-RelativeMap $source
    $right = Get-RelativeMap $target
    $missing = @($left.Keys | Where-Object { -not $right.ContainsKey($_) } | Sort-Object)
    $extra = @($right.Keys | Where-Object { -not $left.ContainsKey($_) } | Sort-Object)
    $changed = @($left.Keys | Where-Object {
            $right.ContainsKey($_) -and $right[$_] -ne $left[$_]
        } | Sort-Object)

    Write-Host ("源：{0} 个文件" -f $left.Count)
    Write-Host ("引擎：{0} 个文件" -f $right.Count)
    Write-Host ("只在源：{0}，只在引擎：{1}，内容不同：{2}" -f $missing.Count, $extra.Count, $changed.Count)
    $sample = @()
    $sample += $missing | ForEach-Object { "  源+  $_" }
    $sample += $extra | ForEach-Object { "  引擎+ $_" }
    $sample += $changed | ForEach-Object { "  改   $_" }
    $sample | Select-Object -First 40 | ForEach-Object { Write-Host $_ }
    if ($sample.Count -gt 40) {
        Write-Host ("  ... 还有 {0} 条" -f ($sample.Count - 40))
    }
    return @{
        Left = $left
        Right = $right
        Missing = $missing
        Extra = $extra
        Changed = $changed
    }
}

function Backup-Tree([string]$Root, [string]$Label) {
    $backup = Join-Path ([System.IO.Path]::GetTempPath()) ("agent-sync-{0}-{1}" -f $Label, (Get-Date -Format 'yyyyMMdd-HHmmss'))
    Write-Step "备份到 $backup"
    $copyArgs = @($Root, $backup, '/E', '/COPY:DAT', '/R:1', '/W:1', '/NFL', '/NDL', '/NJH', '/NJS')
    & robocopy @copyArgs | Out-Null
    if ($LASTEXITCODE -ge 8) {
        throw "备份失败：robocopy exit $LASTEXITCODE"
    }
    return $backup
}

function Mirror-Tree([string]$From, [string]$To) {
    $mirrorArgs = @(
        $From, $To,
        '/MIR',
        '/XD', '.git', '.godot', '__pycache__', '.pytest_cache', '.mypy_cache',
        '/XF', '*.pyc', '*.pyo',
        '/R:1', '/W:1',
        '/NFL', '/NDL', '/NJH', '/NJS'
    )
    & robocopy @mirrorArgs | Out-Null
    if ($LASTEXITCODE -ge 8) {
        throw "镜像失败：robocopy exit $LASTEXITCODE"
    }
}

$diff = Compare-Trees
$hasDiff = ($diff.Missing.Count + $diff.Extra.Count + $diff.Changed.Count) -gt 0
if ($Action -eq 'check') {
    if ($hasDiff) {
        Write-Host 'TREES_DIFFER=1'
        exit 1
    }
    Write-Host 'TREES_MATCH=1'
    exit 0
}

if ($hasDiff -and -not $Force) {
    throw '两棵树不一致。确认方向后加 -Force；pull 会用 Agent 源仓镜像引擎模块，可能删掉引擎侧新增文件。'
}

if ($Action -eq 'pull') {
    $backup = Backup-Tree $target 'engine'
    Write-Step 'Agent 源仓 -> 引擎模块'
    Mirror-Tree $source $target
    Write-Host "已镜像。引擎侧备份：$backup"
    Set-Location $Engine
    git status --short -- modules/agent | Select-Object -First 30
    exit 0
}

if ($Action -eq 'push') {
    $backup = Backup-Tree $source 'agent-repo'
    Write-Step '引擎模块 -> Agent 源仓'
    Mirror-Tree $target $source
    Write-Host "已镜像。Agent 源仓侧备份：$backup"
    Set-Location $AgentRepo
    if ($Commit) {
        git add -- engine/modules/agent
        if ($LASTEXITCODE -ne 0) {
            throw 'git add 失败'
        }
        git commit -m "sync: import engine agent module" -- engine/modules/agent
        if ($LASTEXITCODE -ne 0) {
            throw 'git commit 失败'
        }
    } else {
        Write-Host '未提交。检查后运行：'
        Write-Host '  git add -- engine/modules/agent'
        Write-Host '  git commit -m "sync: import engine agent module"'
    }
    exit 0
}
