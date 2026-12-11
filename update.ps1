param(
    [ValidateSet('status', 'check', 'apply', 'rollback', 'pack')]
    [string]$Action = 'status',

    [ValidateSet('engine', 'agent', 'all')]
    [string]$Component = 'all',

    # Local path or https URL. Relative package paths in the manifest are
    # resolved against this location.
    [string]$Manifest = 'updates/manifest.json',

    # Optional local .zip. When omitted, apply uses the manifest.
    [string]$Package,

    # Install root. Defaults to the directory containing this script.
    [string]$Root = $PSScriptRoot,

    # Required for pack.
    [string]$Version,

    # Output .zip for pack.
    [string]$Out,

    # Wait for this editor PID to exit before replacing files. Use it from a
    # helper process when the editor starts the update and then quits.
    [int]$WaitForProcessId = 0,

    # After a successful apply, start the new editor.
    [switch]$Relaunch,

    # Project passed to the relaunched editor as --path.
    [string]$RelaunchProject,

    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function Write-Step([string]$Text) {
    Write-Host "==> $Text" -ForegroundColor Cyan
}

function Get-Sha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-StatePath {
    return Join-Path $Root 'updates\state.json'
}

function Read-JsonFile([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) {
        return $null
    }
    return Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
}

function Write-JsonFile([string]$Path, $Value) {
    $parent = Split-Path -Parent $Path
    if ($parent -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $Value | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $Path -Encoding utf8
}

function Get-ExeVersion([string]$RootPath) {
    $exe = Join-Path $RootPath 'bin\godot.windows.editor.x86_64.console.exe'
    if (-not (Test-Path -LiteralPath $exe)) {
        return $null
    }
    try {
        $line = & $exe --version 2>$null | Select-Object -First 1
        return ($line -replace '^Godot Engine v', '').Trim()
    } catch {
        return $null
    }
}

function Resolve-Manifest([string]$Location) {
    if ($Location -match '^https?://') {
        Write-Step "读取清单 $Location"
        $raw = Invoke-RestMethod -Uri $Location -TimeoutSec 30
        $base = [Uri]::new([Uri]$Location, '.')
        return @{ Data = $raw; Base = $base; Source = $Location }
    }

    $path = $Location
    if (-not [System.IO.Path]::IsPathRooted($path)) {
        $path = Join-Path $Root $path
    }
    if (-not (Test-Path -LiteralPath $path)) {
        throw "找不到更新清单：$path"
    }
    $raw = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    $dir = Split-Path -Parent (Resolve-Path -LiteralPath $path)
    return @{ Data = $raw; Base = [Uri]::new((Resolve-Path -LiteralPath $dir).Path + [System.IO.Path]::DirectorySeparatorChar); Source = $path }
}

function Resolve-PackageLocation($ManifestInfo, [string]$Name) {
    if ($Name -match '^https?://') {
        return $Name
    }
    if ([System.IO.Path]::IsPathRooted($Name)) {
        return $Name
    }
    return [Uri]::new($ManifestInfo.Base, $Name).LocalPath
}

function Get-ComponentState($State, [string]$Name) {
    if ($null -eq $State) {
        return $null
    }
    return $State.$Name
}

function Show-Status {
    $state = Read-JsonFile (Get-StatePath)
    $exeVersion = Get-ExeVersion $Root
    Write-Step '本地状态'
    Write-Host ("安装目录：{0}" -f $Root)
    Write-Host ("引擎二进制：{0}" -f ($(if ($exeVersion) { $exeVersion } else { '<未找到>' })))
    foreach ($name in @('engine', 'agent')) {
        $item = Get-ComponentState $state $name
        if ($null -eq $item) {
            Write-Host ("{0,-7}: 未记录更新" -f $name)
        } else {
            Write-Host ("{0,-7}: {1}  ({2})" -f $name, $item.version, $item.updated_at)
        }
    }
}

function Show-Check {
    $state = Read-JsonFile (Get-StatePath)
    $manifestInfo = Resolve-Manifest $Manifest
    $manifest = $manifestInfo.Data
    Write-Step '检查更新'
    Write-Host ("清单：{0}" -f $manifestInfo.Source)
    foreach ($name in @('engine', 'agent')) {
        $remote = $manifest.$name
        if ($null -eq $remote) {
            continue
        }
        $local = Get-ComponentState $state $name
        $localVersion = if ($local) { $local.version } else { '<未记录>' }
        $mark = if ($local -and $local.version -eq $remote.version) { '已是最新' } else { '可更新' }
        Write-Host ("{0,-7}: 本地 {1} -> 远端 {2}  [{3}]" -f $name, $localVersion, $remote.version, $mark)
        if ($remote.package) {
            Write-Host ("          包：{0}" -f $remote.package)
        }
    }
}

function Assert-EditorClosed {
    $running = Get-Process -Name 'godot.windows.editor.x86_64', 'godot.windows.editor.x86_64.console' -ErrorAction SilentlyContinue
    if ($running -and -not $Force) {
        throw '编辑器仍在运行。请先关闭编辑器，或加 -Force 跳过检查（Windows 仍会拒绝覆盖被占用的 exe）。'
    }
}

function Wait-ForEditorExit {
    if ($WaitForProcessId -le 0) {
        return
    }
    Write-Step "等待编辑器进程 $WaitForProcessId 退出"
    $deadline = (Get-Date).AddMinutes(2)
    while (Get-Process -Id $WaitForProcessId -ErrorAction SilentlyContinue) {
        if ((Get-Date) -gt $deadline) {
            throw "等待编辑器退出超时：$WaitForProcessId"
        }
        Start-Sleep -Milliseconds 250
    }
    Write-Host '编辑器已退出，开始替换文件。'
}

function Start-UpdatedEditor {
    if (-not $Relaunch) {
        return
    }
    $exe = Join-Path $Root 'bin\godot.windows.editor.x86_64.exe'
    if (-not (Test-Path -LiteralPath $exe)) {
        Write-Host '找不到新的编辑器 exe，跳过重启。' -ForegroundColor Yellow
        return
    }
    $args = @('--editor')
    if ($RelaunchProject) {
        $args += @('--path', $RelaunchProject)
    }
    Write-Step '重启编辑器'
    Start-Process -FilePath $exe -ArgumentList $args | Out-Null
}

function Read-PackageManifest([string]$StageDir) {
    $candidates = @(
        (Join-Path $StageDir 'update.json'),
        (Join-Path $StageDir 'godot-update.json')
    )
    Get-ChildItem -LiteralPath $StageDir -Filter '*.json' -File -ErrorAction SilentlyContinue |
        ForEach-Object { if ($candidates -notcontains $_.FullName) { $candidates += $_.FullName } }
    foreach ($path in $candidates) {
        if (Test-Path -LiteralPath $path) {
            return @{ Path = $path; Data = (Get-Content -LiteralPath $path -Raw | ConvertFrom-Json) }
        }
    }
    throw "更新包里没有 update.json：$StageDir"
}

function Assert-SafeRelativePath([string]$Path) {
    if ([System.IO.Path]::IsPathRooted($Path)) {
        throw "更新包包含绝对路径：$Path"
    }
    $normalized = $Path -replace '\\', '/'
    if ($normalized -split '/' -contains '..') {
        throw "更新包包含越界路径：$Path"
    }
}

function Install-FileSet([string]$StageDir, $Files, [string]$BackupDir, [string]$Label) {
    $installed = @()
    foreach ($file in $Files) {
        $relative = [string]$file.path
        Assert-SafeRelativePath $relative
        $source = Join-Path $StageDir $relative
        if (-not (Test-Path -LiteralPath $source)) {
            throw "更新包缺少文件：$relative"
        }
        $expected = ([string]$file.sha256).ToLowerInvariant()
        if ($expected) {
            $actual = Get-Sha256 $source
            if ($actual -ne $expected) {
                throw "文件校验失败：$relative`n期望 $expected`n实际 $actual"
            }
        }

        $dest = Join-Path $Root $relative
        $destDir = Split-Path -Parent $dest
        if (-not (Test-Path -LiteralPath $destDir)) {
            New-Item -ItemType Directory -Path $destDir -Force | Out-Null
        }

        $backup = Join-Path $BackupDir $relative
        $backupParent = Split-Path -Parent $backup
        if (-not (Test-Path -LiteralPath $backupParent)) {
            New-Item -ItemType Directory -Path $backupParent -Force | Out-Null
        }

        $tmp = "$dest.new"
        Copy-Item -LiteralPath $source -Destination $tmp -Force
        $restore = $false
        if (Test-Path -LiteralPath $dest) {
            Copy-Item -LiteralPath $dest -Destination $backup -Force
            $restore = $true
        }
        try {
            Move-Item -LiteralPath $tmp -Destination $dest -Force
        } catch {
            if ($restore) {
                Copy-Item -LiteralPath $backup -Destination $dest -Force
            }
            throw
        }
        $installed += [pscustomobject]@{ path = $relative; backup = $backup; existed = $restore; sha256 = (Get-Sha256 $dest) }
    }
    Write-Host ("已安装 {0} 个文件（{1}）" -f $installed.Count, $Label)
    return $installed
}

function Invoke-Apply {
    Wait-ForEditorExit
    $state = Read-JsonFile (Get-StatePath)
    if ($null -eq $state) {
        $state = [pscustomobject]@{ schema = 1 }
    }

    $components = if ($Component -eq 'all') { @('engine', 'agent') } else { @($Component) }
    $components = @($components)
    if ($Package -and $components.Count -ne 1) {
        throw '使用 -Package 时请指定 -Component engine 或 -Component agent'
    }
    $manifestInfo = $null
    if (-not $Package) {
        $manifestInfo = Resolve-Manifest $Manifest
    }

    foreach ($name in $components) {
        $packagePath = $Package
        $remote = $null
        $remoteVersion = $null
        if (-not $packagePath) {
            $remote = $manifestInfo.Data.$name
            if ($null -eq $remote) {
                Write-Host "清单里没有 $name，跳过。"
                continue
            }
            $packagePath = Resolve-PackageLocation $manifestInfo $remote.package
            $remoteVersion = [string]$remote.version
            if (-not $packagePath) {
                throw "$name 没有 package 字段"
            }
            if ($packagePath -match '^https?://') {
                Write-Host ("下载 {0} {1}：{2}" -f $name, $remoteVersion, $packagePath) -ForegroundColor DarkGray
                $downloadDir = Join-Path $Root 'updates\downloads'
                if (-not (Test-Path -LiteralPath $downloadDir)) {
                    New-Item -ItemType Directory -Path $downloadDir -Force | Out-Null
                }
                $target = Join-Path $downloadDir ([System.IO.Path]::GetFileName(([Uri]$packagePath).AbsolutePath))
                Invoke-WebRequest -Uri $packagePath -OutFile $target -TimeoutSec 300
                $packagePath = $target
            } else {
                Write-Host ("使用本地包 {0} {1}：{2}" -f $name, $remoteVersion, $packagePath) -ForegroundColor DarkGray
            }
        }

        if (-not (Test-Path -LiteralPath $packagePath)) {
            throw "找不到更新包：$packagePath"
        }
        $shaExpected = if ($remote -and $remote.sha256) { ([string]$remote.sha256).ToLowerInvariant() } else { $null }
        if ($shaExpected) {
            $shaActual = Get-Sha256 $packagePath
            if ($shaActual -ne $shaExpected) {
                throw "更新包校验失败：`n期望 $shaExpected`n实际 $shaActual"
            }
        }

        Assert-EditorClosed

        $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
        $stageRoot = Join-Path $Root ('updates\staging\' + $name + '-' + $stamp)
        New-Item -ItemType Directory -Path $stageRoot -Force | Out-Null
        Expand-Archive -LiteralPath $packagePath -DestinationPath $stageRoot -Force

        # Compress-Archive may nest everything under one folder; find the
        # directory that actually contains update.json.
        $packageRoot = $stageRoot
        $found = Get-ChildItem -LiteralPath $stageRoot -Filter 'update.json' -File -Recurse | Select-Object -First 1
        if ($found) {
            $packageRoot = Split-Path -Parent $found.FullName
        }
        $packageManifest = Read-PackageManifest $packageRoot
        $meta = $packageManifest.Data
        if ([int]$meta.schema -ne 1) {
            throw "不支持的更新包 schema：$($meta.schema)"
        }
        if ($meta.component -and ([string]$meta.component -ne $name)) {
            throw "更新包组件是 $($meta.component)，不能安装为 $name"
        }
        if ($remoteVersion -and ([string]$meta.version -ne $remoteVersion)) {
            throw "包内版本 $($meta.version) 与清单 $remoteVersion 不一致"
        }

        $backupDir = Join-Path $Root ('updates\backups\' + $name + '-' + $stamp)
        $installed = Install-FileSet $packageRoot $meta.files $backupDir $name

        $previous = Get-ComponentState $state $name
        $record = [pscustomobject]@{
            version    = [string]$meta.version
            updated_at = (Get-Date).ToString('o')
            source     = $packagePath
            backup     = $backupDir
            files      = $installed
            restart    = if ($null -ne $meta.restart_required) { [bool]$meta.restart_required } else { $true }
        }
        $state | Add-Member -NotePropertyName $name -NotePropertyValue $record -Force
        $state | Add-Member -NotePropertyName 'schema' -NotePropertyValue 1 -Force
        Write-JsonFile (Get-StatePath) $state
        Write-Host ("{0} 已更新到 {1}，备份：{2}" -f $name, $meta.version, $backupDir) -ForegroundColor Green
    }
    if ($Relaunch) {
        Write-Host '完成，准备重启编辑器。'
    } else {
        Write-Host '完成。若更新了 exe，请重新启动编辑器。'
    }
    Start-UpdatedEditor
}

function Invoke-Rollback {
    $state = Read-JsonFile (Get-StatePath)
    if ($null -eq $state) {
        throw '没有更新记录，无法回滚。'
    }
    $components = if ($Component -eq 'all') { @('engine', 'agent') } else { @($Component) }
    $components = @($components)
    Assert-EditorClosed
    foreach ($name in $components) {
        $record = Get-ComponentState $state $name
        if ($null -eq $record -or -not $record.backup) {
            Write-Host "$name 没有可回滚的备份。"
            continue
        }
        if (-not (Test-Path -LiteralPath $record.backup)) {
            throw "备份目录不存在：$($record.backup)"
        }
        foreach ($file in $record.files) {
            if (-not $file.existed) {
                $dest = Join-Path $Root ([string]$file.path)
                if (Test-Path -LiteralPath $dest) {
                    Remove-Item -LiteralPath $dest -Force
                }
                continue
            }
            $backup = Join-Path $record.backup ([string]$file.path)
            if (-not (Test-Path -LiteralPath $backup)) {
                throw "备份文件缺失：$backup"
            }
            $dest = Join-Path $Root ([string]$file.path)
            $destDir = Split-Path -Parent $dest
            if (-not (Test-Path -LiteralPath $destDir)) {
                New-Item -ItemType Directory -Path $destDir -Force | Out-Null
            }
            Copy-Item -LiteralPath $backup -Destination $dest -Force
        }
        $state.PSObject.Properties.Remove($name)
        Write-JsonFile (Get-StatePath) $state
        Write-Host ("{0} 已回滚到更新前版本。" -f $name) -ForegroundColor Green
    }
}

function Invoke-Pack {
    if (-not $Version) {
        throw 'pack 需要 -Version，例如 -Version 4.8.stable.custom_build.7b5bd4405'
    }
    if (-not $Out) {
        throw 'pack 需要 -Out，例如 -Out updates\godot-engine.zip'
    }
    $components = if ($Component -eq 'all') { @('engine', 'agent') } else { @($Component) }
    $components = @($components)
    if ($components.Count -ne 1) {
        throw 'pack 一次只打包一个组件，请指定 -Component engine 或 -Component agent'
    }
    $name = $components[0]
    $stage = Join-Path ([System.IO.Path]::GetTempPath()) ('godot-update-pack\' + $name + '-' + ($Version -replace '[^\w\.-]', '_'))
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
    New-Item -ItemType Directory -Path $stage -Force | Out-Null

    $files = @()
    foreach ($exeName in @('godot.windows.editor.x86_64.exe', 'godot.windows.editor.x86_64.console.exe')) {
        $source = Join-Path $Root ('bin\' + $exeName)
        if (-not (Test-Path -LiteralPath $source)) {
            if ($exeName -like '*.console.exe') {
                continue
            }
            throw "找不到 $source，请先构建。"
        }
        $relative = 'bin/' + $exeName
        $dest = Join-Path $stage $relative
        $destDir = Split-Path -Parent $dest
        if (-not (Test-Path -LiteralPath $destDir)) {
            New-Item -ItemType Directory -Path $destDir -Force | Out-Null
        }
        Copy-Item -LiteralPath $source -Destination $dest -Force
        $files += [pscustomobject]@{ path = $relative; sha256 = (Get-Sha256 $dest) }
    }

    if ($name -eq 'agent') {
        $agentVersion = Join-Path $Root 'modules\agent\VERSION'
        if (Test-Path -LiteralPath $agentVersion) {
            $relative = 'modules/agent/VERSION'
            $dest = Join-Path $stage $relative
            $destDir = Split-Path -Parent $dest
            if (-not (Test-Path -LiteralPath $destDir)) {
                New-Item -ItemType Directory -Path $destDir -Force | Out-Null
            }
            Copy-Item -LiteralPath $agentVersion -Destination $dest -Force
            $files += [pscustomobject]@{ path = $relative; sha256 = (Get-Sha256 $dest) }
        }
    }

    $meta = [pscustomobject]@{
        schema           = 1
        component        = $name
        version          = $Version
        built_at         = (Get-Date).ToString('o')
        delivery         = 'binary'
        restart_required = $true
        files            = $files
    }
    Write-JsonFile (Join-Path $stage 'update.json') $meta

    $outPath = $Out
    if (-not [System.IO.Path]::IsPathRooted($outPath)) {
        $outPath = Join-Path $Root $outPath
    }
    $outDir = Split-Path -Parent $outPath
    if (-not (Test-Path -LiteralPath $outDir)) {
        New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    }
    if (Test-Path -LiteralPath $outPath) {
        Remove-Item -LiteralPath $outPath -Force
    }
    Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $outPath -CompressionLevel Optimal
    $sha = Get-Sha256 $outPath
    Write-Host ("已生成 {0}" -f $outPath)
    Write-Host ("版本：{0}" -f $Version)
    Write-Host ("SHA-256：{0}" -f $sha)
    Write-Host '把该 SHA-256 和包文件名写入清单的对应组件。'
}

switch ($Action) {
    'status' { Show-Status }
    'check' { Show-Check }
    'apply' { Invoke-Apply }
    'rollback' { Invoke-Rollback }
    'pack' { Invoke-Pack }
}
