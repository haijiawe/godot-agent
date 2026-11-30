param(
    [Parameter(Mandatory = $true)]
    [string]$Exe,
    [int]$Port = 4311,
    [string]$Token = "dev"
)

$ErrorActionPreference = "Stop"
$kitDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$projectDir = Join-Path $kitDir "demo-project"
$scene = Join-Path $projectDir "main.tscn"

if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) {
    throw "找不到引擎二进制：$Exe"
}
if (-not (Test-Path -LiteralPath $scene -PathType Leaf)) {
    throw "找不到场景：$scene"
}

# 只检查端口是否被占，不杀任何已有 Godot 进程：这是参与者的机器。
$busy = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
if ($busy) {
    throw "端口 $Port 已被占用（PID $($busy[0].OwningProcess)）。换一个 -Port，或先关掉占用者。"
}

Write-Host "kit      : $kitDir"
Write-Host "project  : $projectDir"
Write-Host "port     : $Port"
Write-Host "token    : $Token"
Write-Host "profile  : editor-write (--agent-write)"
Write-Host ""
Write-Host "引擎日志会持续打印。保持本窗口打开；Ctrl+C 停止。"
Write-Host ""

& $Exe --headless --editor `
    --path $projectDir `
    --agent-port $Port `
    --agent-token $Token `
    --agent-write `
    $scene
