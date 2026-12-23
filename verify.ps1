param(
    [string]$Exe = '',
    # Probe tier: 'default' (smoke + external, legacy), 'fast' (timed <=60s probes),
    # 'all' (the whole suite through run_all.py). -Full is kept for compatibility
    # and runs the legacy 4-probe set (default plus workbench and plugin-tools).
    [ValidateSet('', 'default', 'fast', 'all')]
    [string]$Tier = '',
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

if (-not $Tier) {
    $Tier = if ($Full) { 'legacy-full' } else { 'default' }
}

& $python 'modules\agent\tools\check.py'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $python 'modules\agent\tools\i18n_audit.py' --check
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Tier -eq 'fast' -or $Tier -eq 'all') {
    $report = Join-Path $root "verify-$Tier.json"
    $runArgs = @('modules\agent\tests\run_all.py', '--exe', $exe, '-j', '4', '--report', $report)
    if ($Tier -eq 'fast') { $runArgs += '--fast' }
    & $python @runArgs
    $code = $LASTEXITCODE
    if (Test-Path -LiteralPath $report) { Write-Output "report: $report" }
    if ($code -ne 0) { exit $code }
    Write-Output "VERIFY=PASS ($Tier)"
    exit 0
}

& $python 'modules\agent\tests\g1_smoke.py' --exe $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $python 'modules\agent\tests\g7_external.py' --exe $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Tier -eq 'legacy-full') {
    & $python 'modules\agent\tests\g6_workbench.py' --exe $exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    & $python 'modules\agent\tests\g284_plugin_tools.py' --exe $exe
    exit $LASTEXITCODE
}

Write-Output 'VERIFY=PASS'
