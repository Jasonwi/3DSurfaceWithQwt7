<#
.SYNOPSIS
    一键编译 qwtplot3d 并生成可独立运行的便携版目录（portable）。
.DESCRIPTION
    自动探测 Qt 与 CMake，按需配置并编译 qwtplot3d（Release），把 exe 和 Qwt DLL
    复制到输出目录，再运行 windeployqt 收集 Qt 运行库与插件。
    运行 .\build-portable.ps1 -Help 可查看中文说明。
#>
[CmdletBinding()]
param(
    [string]$QtPath = '',
    [string]$BuildDir = 'build-win',
    [string]$OutDir = '',
    [string]$Generator = 'Visual Studio 17 2022',
    [string]$Arch = 'x64',
    [switch]$Reconfigure,
    [switch]$NoBuild,
    [switch]$SmokeTest,
    [switch]$Help
)

$ErrorActionPreference = 'Stop'
$Root = $PSScriptRoot
if (-not $Root) { $Root = Split-Path -Parent $MyInvocation.MyCommand.Path }
$Root = (Resolve-Path -LiteralPath $Root).Path

function Show-Usage {
    Write-Host @'
用法：
  .\build-portable.ps1 [参数]

说明：
  自动完成 qwtplot3d 的 Release 编译与便携版打包，产物默认位于 build-win\portable。
  脚本只生成文件，不会提交 Git。

参数：
  -QtPath <路径>       Qt 6 MSVC x64 安装目录（含 bin\windeployqt.exe）。
                       省略时依次检查环境变量 QT_DIR / QTDIR 及 C:\Qt、D:\Qt 等常见目录。
  -BuildDir <路径>     CMake 构建目录，默认 build-win。
  -OutDir <路径>       便携版输出目录，默认 <BuildDir>\portable。
  -Generator <名称>    CMake 生成器，默认 "Visual Studio 17 2022"。
  -Arch <架构>         CMake 架构，默认 x64。
  -Reconfigure         即使已有 CMakeCache.txt 也重新执行 CMake 配置。
  -NoBuild             跳过配置与编译，直接用现有 build-win\bin\Release 重新打包。
  -SmokeTest           打包后在干净 PATH 下启动程序 3 秒，确认进程正常响应后关闭。
  -Help                显示本帮助。

示例：
  .\build-portable.ps1
  .\build-portable.ps1 -QtPath "C:\Qt\6.9.3\msvc2022_64" -SmokeTest
  .\build-portable.ps1 -OutDir "dist\portable" -Reconfigure
  .\build-portable.ps1 -NoBuild

如果 PowerShell 提示禁止运行脚本，可执行：
  powershell -ExecutionPolicy Bypass -File .\build-portable.ps1
'@
}

if ($Help) { Show-Usage; exit 0 }

function Write-Step([string]$Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Write-Ok([string]$Message) { Write-Host "[OK] $Message" -ForegroundColor Green }
function Write-Warn([string]$Message) { Write-Host "[WARN] $Message" -ForegroundColor Yellow }

function Resolve-RepoPath([string]$Path) {
    if ([System.IO.Path]::IsPathRooted($Path)) { return [System.IO.Path]::GetFullPath($Path) }
    return [System.IO.Path]::GetFullPath((Join-Path $Root $Path))
}

function Test-QtRoot([string]$Path) {
    if (-not $Path) { return $false }
    $deploy = Join-Path $Path 'bin\windeployqt.exe'
    $config = Join-Path $Path 'lib\cmake\Qt6\Qt6Config.cmake'
    return ((Test-Path -LiteralPath $deploy) -and (Test-Path -LiteralPath $config))
}

function Get-QtVersionScore([string]$Path) {
    $versionName = Split-Path -Leaf (Split-Path -Parent $Path)
    $parts = $versionName -split '\.'
    if ($parts.Count -ge 2 -and $parts[0] -match '^\d+$' -and $parts[1] -match '^\d+$') {
        $patch = 0
        if ($parts.Count -ge 3 -and $parts[2] -match '^\d+$') { $patch = [int]$parts[2] }
        return ([int]$parts[0] * 1000000 + [int]$parts[1] * 1000 + $patch)
    }
    return 0
}

function Find-Qt([string]$Hint) {
    if ($Hint) {
        $resolved = Resolve-RepoPath $Hint
        if (Test-QtRoot $resolved) { return $resolved }
        throw "指定的 Qt 目录无效：$Hint。该目录需包含 bin\windeployqt.exe 与 lib\cmake\Qt6\Qt6Config.cmake。"
    }
    foreach ($envName in @('QT_DIR', 'QTDIR')) {
        $candidate = [Environment]::GetEnvironmentVariable($envName)
        if ($candidate -and (Test-QtRoot $candidate)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    $searchRoots = @(
        'C:\Qt',
        'D:\Qt',
        (Join-Path $env:USERPROFILE 'Qt'),
        (Join-Path $env:ProgramFiles 'Qt')
    )
    $found = @()
    foreach ($searchRoot in $searchRoots) {
        if (-not (Test-Path -LiteralPath $searchRoot)) { continue }
        $dirs = Get-ChildItem -LiteralPath $searchRoot -Directory -Recurse -Depth 3 -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^msvc(2022|2019)_64$' }
        foreach ($dir in $dirs) {
            if (Test-QtRoot $dir.FullName) { $found += $dir.FullName }
        }
    }
    if ($found.Count -eq 0) {
        throw "未找到可用的 Qt 6 MSVC x64 安装。请安装 Qt 6 MSVC 2022 64-bit（含 Widgets、OpenGL Widgets、SVG 组件），或使用 -QtPath 指定。"
    }
    $best = $null
    $bestScore = -1
    foreach ($dir in ($found | Select-Object -Unique)) {
        $score = Get-QtVersionScore $dir
        if ($dir -match 'msvc2022_64$') { $score += 1000000000 }
        if ($score -gt $bestScore) { $bestScore = $score; $best = $dir }
    }
    return $best
}

function Find-CMake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "未在 PATH 中找到 cmake。请安装 CMake 并加入 PATH，或使用 Developer PowerShell for VS 2022。"
}

# ---------- 主流程 ----------
$BuildDirAbs = Resolve-RepoPath $BuildDir
if (-not $OutDir) { $OutDir = Join-Path $BuildDir 'portable' }
$OutDirAbs = Resolve-RepoPath $OutDir

if (-not (Test-Path -LiteralPath (Join-Path $Root 'CMakeLists.txt'))) {
    throw "脚本必须放在仓库根目录运行：未找到 $Root\CMakeLists.txt。"
}

$QtPath = Find-Qt $QtPath
Write-Ok "Qt: $QtPath"
$cmake = Find-CMake
Write-Ok "CMake: $cmake"
$env:Path = (Join-Path $QtPath 'bin') + ';' + $env:Path

if (-not $NoBuild) {
    $cache = Join-Path $BuildDirAbs 'CMakeCache.txt'
    $needConfigure = $Reconfigure -or (-not (Test-Path -LiteralPath $cache))
    if ($needConfigure) {
        Write-Step "配置 CMake 工程（$Generator / $Arch）"
        $configureArgs = @(
            '-S', $Root,
            '-B', $BuildDirAbs,
            '-G', $Generator,
            '-A', $Arch,
            "-DCMAKE_PREFIX_PATH=$QtPath",
            '-DQWT_CONFIG_BUILD_EXAMPLE=ON',
            '-DQWT_CONFIG_QWTPLOT_3D=ON',
            '-DQWT_CONFIG_BUILD_PLAYGROUND=OFF',
            '-DQWT_CONFIG_BUILD_STATIC_EXAMPLE=OFF'
        )
        & $cmake @configureArgs
        if ($LASTEXITCODE -ne 0) { throw "CMake 配置失败（退出码 $LASTEXITCODE）。" }
        Write-Ok "CMake 配置完成"
    } else {
        Write-Ok "复用已有配置：$cache（需要重新配置请加 -Reconfigure）"
    }
    Write-Step "编译目标 qwtplot3d（Release）"
    & $cmake --build $BuildDirAbs --config Release --target qwtplot3d --parallel
    if ($LASTEXITCODE -ne 0) { throw "CMake 编译失败（退出码 $LASTEXITCODE）。" }
    Write-Ok "编译完成"
} else {
    Write-Warn "已指定 -NoBuild，跳过配置与编译。"
}

$binDir = Join-Path $BuildDirAbs 'bin\Release'
$artifacts = @('qwtplot3d.exe', 'qwtplot3d.dll', 'qwtplot.dll', 'qwtcore.dll')
foreach ($name in $artifacts) {
    $file = Join-Path $binDir $name
    if (-not (Test-Path -LiteralPath $file)) {
        throw "找不到编译产物：$file。请先完成编译（去掉 -NoBuild）或检查构建目录。"
    }
}

$running = Get-Process -Name qwtplot3d -ErrorAction SilentlyContinue
if ($running) {
    Write-Warn "检测到正在运行的 qwtplot3d.exe，先关闭以释放文件占用。"
    $running | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 600
}

Write-Step "复制程序与 Qwt DLL 到 $OutDirAbs"
New-Item -ItemType Directory -Force -Path $OutDirAbs | Out-Null
foreach ($name in $artifacts) {
    Copy-Item -LiteralPath (Join-Path $binDir $name) -Destination (Join-Path $OutDirAbs $name) -Force
}

Write-Step "运行 windeployqt 收集 Qt 运行库与插件"
$windeployqt = Join-Path $QtPath 'bin\windeployqt.exe'
$deployedExe = Join-Path $OutDirAbs 'qwtplot3d.exe'
& $windeployqt --release $deployedExe
if ($LASTEXITCODE -ne 0) { throw "windeployqt 执行失败（退出码 $LASTEXITCODE）。" }

$required = @(
    'qwtplot3d.exe', 'qwtplot3d.dll', 'qwtplot.dll', 'qwtcore.dll',
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6OpenGL.dll', 'Qt6OpenGLWidgets.dll',
    'platforms\qwindows.dll'
)
$missing = @()
foreach ($rel in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $OutDirAbs $rel))) { $missing += $rel }
}
if ($missing.Count -gt 0) {
    throw "便携目录缺少必要文件：$($missing -join ', ')。请检查 windeployqt 的输出。"
}

if ($SmokeTest) {
    Write-Step "冒烟测试：在干净 PATH 下启动程序"
    $savedPath = $env:Path
    try {
        $env:Path = 'C:\Windows\system32;C:\Windows;C:\Windows\System32\Wbem'
        $proc = Start-Process -FilePath $deployedExe -WorkingDirectory $OutDirAbs -PassThru
        Start-Sleep -Seconds 3
        if ($proc.HasExited) {
            throw "冒烟测试失败：程序提前退出（退出码 $($proc.ExitCode)）。"
        }
        $live = Get-Process -Id $proc.Id -ErrorAction SilentlyContinue
        if (-not $live -or -not $live.Responding) {
            if ($live) { Stop-Process -Id $proc.Id -Force }
            throw "冒烟测试失败：程序无响应。"
        }
        $title = $live.MainWindowTitle
        Stop-Process -Id $proc.Id -Force
        Write-Ok "冒烟测试通过（窗口标题：$title）"
    } finally {
        $env:Path = $savedPath
    }
}

$exeInfo = Get-Item -LiteralPath $deployedExe
$hash = (Get-FileHash -LiteralPath $deployedExe -Algorithm SHA256).Hash
Write-Host ''
Write-Ok "便携版已生成：$OutDirAbs"
Write-Host "    可执行文件：$deployedExe"
Write-Host "    文件大小：$($exeInfo.Length) 字节"
Write-Host "    SHA256：$hash"
Write-Host "    将整个目录复制到其他 Windows x64 电脑即可运行（无需安装 Qt）。"
