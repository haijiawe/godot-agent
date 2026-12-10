param(
    [int]$Jobs = 6,
    [switch]$Tests
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$scons = 'D:\Dev\Python315\Scripts\scons.exe'
if (-not (Test-Path -LiteralPath $scons)) {
    $scons = (Get-Command scons -ErrorAction Stop).Source
}

$arguments = @(
    'platform=windows'
    'target=editor'
    'accesskit=no'
    'd3d12=no'
    'module_agent_enabled=yes'
    "-j$Jobs"
)
if ($Tests) {
    $arguments += 'tests=yes'
}

& $scons @arguments
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

$exe = Join-Path $root 'bin\godot.windows.editor.x86_64.console.exe'
if ($Tests) {
    & $exe --test --test-case='*[Agent]*'
    exit $LASTEXITCODE
}

& $exe --version
