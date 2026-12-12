param(
    [int]$Jobs = 8,
    [string]$DestRoot = '',
    [switch]$SkipRelease,
    [switch]$SkipDebug,
    [switch]$InstallOnly
)

# Build the export templates for this exact engine version and install them where
# the editor looks for them. Run this after any version bump: a stale template
# directory silently breaks every export.run with "template not found".

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

if ([string]::IsNullOrWhiteSpace($DestRoot)) {
    $DestRoot = Join-Path $env:APPDATA 'Godot\export_templates'
}

# The directory name must match what the editor looks up. Ask the editor itself
# instead of re-deriving the rule from version.py.
$version = ''
$editor = Join-Path $root 'bin\godot.windows.editor.x86_64.console.exe'
if (Test-Path -LiteralPath $editor) {
    $raw = (& $editor --version 2>$null | Select-Object -First 1)
    if ($raw) {
        $version = ($raw.Trim() -split '\s+')[0] -replace '\.custom_build\..*$', ''
    }
}
if ([string]::IsNullOrWhiteSpace($version)) {
    $py = Get-Content (Join-Path $root 'version.py') -Raw
    $major = [regex]::Match($py, 'major\s*=\s*(\d+)').Groups[1].Value
    $minor = [regex]::Match($py, 'minor\s*=\s*(\d+)').Groups[1].Value
    $patch = [regex]::Match($py, 'patch\s*=\s*(\d+)').Groups[1].Value
    $status = [regex]::Match($py, 'status\s*=\s*"([^"]*)"').Groups[1].Value
    if ($patch -eq '0') {
        $version = "$major.$minor.$status"
    } else {
        $version = "$major.$minor.$patch.$status"
    }
    Write-Host "editor binary not found; derived version from version.py: $version"
}

$targets = @()
if (-not $SkipRelease) { $targets += 'template_release' }
if (-not $SkipDebug) { $targets += 'template_debug' }
if ($targets.Count -eq 0) {
    throw 'nothing to build: both -SkipRelease and -SkipDebug were passed'
}

$scons = 'D:\Dev\Python315\Scripts\scons.exe'
if (-not (Test-Path -LiteralPath $scons)) {
    $scons = (Get-Command scons -ErrorAction Stop).Source
}

if (-not $InstallOnly) {
    foreach ($t in $targets) {
        Write-Host "== building $t (version $version) =="
        & $scons platform=windows "target=$t" arch=x86_64 accesskit=no d3d12=no "-j$Jobs"
        if ($LASTEXITCODE -ne 0) {
            throw "scons target=$t failed with $LASTEXITCODE"
        }
    }
} else {
    Write-Host "== install only: reusing whatever is already in bin\ =="
}

$dest = Join-Path $DestRoot $version
New-Item -ItemType Directory -Force -Path $dest | Out-Null

$map = @{
    'template_release' = @{ src = 'godot.windows.template_release.x86_64'; dst = 'windows_release_x86_64' }
    'template_debug'   = @{ src = 'godot.windows.template_debug.x86_64';   dst = 'windows_debug_x86_64' }
}

foreach ($t in $targets) {
    $entry = $map[$t]
    foreach ($suffix in @('.exe', '.console.exe')) {
        $src = Join-Path (Join-Path $root 'bin') ($entry.src + $suffix)
        if (-not (Test-Path -LiteralPath $src)) {
            throw "missing build product: $src"
        }
        $dst = Join-Path $dest ($entry.dst + $suffix)
        Copy-Item -LiteralPath $src -Destination $dst -Force
        $mb = [math]::Round((Get-Item -LiteralPath $dst).Length / 1MB, 1)
        Write-Host ("  {0} -> {1} ({2} MB)" -f (Split-Path $src -Leaf), $dst, $mb)
    }
}

Write-Host ''
Write-Host "templates installed: $dest"
Write-Host 'Restart the editor (or close any running game) before exporting.'
Get-ChildItem -LiteralPath $dest | Select-Object Name, @{ n = 'MB'; e = { [math]::Round($_.Length / 1MB, 2) } } | Format-Table -AutoSize
