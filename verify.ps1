param(
    [string]$Exe = '',
    [switch]$Full
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$python = 'D:\Dev\Python315\python.exe'
if (-not (Test-Path -LiteralPath $python)) {
    $python = (Get-Command python -ErrorAction Stop).Source
}

$exe = if ($Exe) { (Resolve-Path -LiteralPath $Exe).Path } else { Join-Path $root 'bin\godot.windows.editor.x86_64.console.exe' }
if (-not (Test-Path -LiteralPath $exe)) {
    throw "engine binary not found: $exe"
}

& $python 'modules\agent\tools\check.py'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $python 'modules\agent\tools\i18n_audit.py' --check
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $python 'modules\agent\tests\g1_smoke.py' --exe $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $python 'modules\agent\tests\g7_external.py' --exe $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Full) {
    & $python 'modules\agent\tests\g6_workbench.py' --exe $exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    & $python 'modules\agent\tests\g284_plugin_tools.py' --exe $exe
    exit $LASTEXITCODE
}

Write-Output 'VERIFY=PASS'
