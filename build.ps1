# Zlauncher 1.0.0 - Windows x64 build automation
[CmdletBinding()]
param(
    [string]$ProjectDir = $PSScriptRoot,
    [string]$GoosePath,
    [string]$VcpkgRoot,
    [switch]$Package
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
function Run-Native([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$(Split-Path $Exe -Leaf) failed (exit $LASTEXITCODE)." }
}
function Find-Exe([string]$Name, [string[]]$Candidates) {
    foreach ($candidate in $Candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    $cmd = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd) { return $cmd.Source }
    throw "Cannot locate $Name. Install it or supply its path."
}
$stage = $null
$success = $false
Push-Location
try {
    if ($env:OS -ne 'Windows_NT') { throw 'This build requires Windows x64.' }
    $root = (Resolve-Path -LiteralPath $ProjectDir).Path
    Set-Location -LiteralPath $root
    Write-Host '[1/6] Checking project files' -ForegroundColor Cyan
    foreach ($name in @('zlauncher.goose','zlauncher_win.c','zl-install.c','CMakeLists.txt','vcpkg.json','window-lock.jar')) {
        if (-not (Test-Path -LiteralPath (Join-Path $root $name) -PathType Leaf)) { throw "Missing project file: $name" }
    }
    if ($Package -and -not (Test-Path -LiteralPath (Join-Path $root 'package-portable.ps1') -PathType Leaf)) { throw 'Missing package-portable.ps1' }
    Write-Host '[2/6] Initializing Visual Studio x64 build environment' -ForegroundColor Cyan
    $vswhere = Find-Exe 'vswhere.exe' @("${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe")
    $vs = & $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'Visual Studio 2022 with MSVC x64 tools was not found.' }
    $vs = [string]($vs | Select-Object -First 1)
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw "Missing $vcvars" }
    # Import the batch file environment into this PowerShell process.
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $env:ComSpec
    $psi.Arguments = '/d /c call "%ZL_BUILD_VCVARS%" >nul && set'
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.EnvironmentVariables['ZL_BUILD_VCVARS'] = $vcvars
    $p = [System.Diagnostics.Process]::Start($psi)
    try { $envText = $p.StandardOutput.ReadToEnd(); $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw 'vcvars64.bat failed.' } }
    finally { $p.Dispose() }
    foreach ($line in ($envText -split '\r?\n')) {
        if ($line -match '^([^=]+)=(.*)$' -and $Matches[1] -ne 'ZL_BUILD_VCVARS') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { throw 'MSVC environment is not x64.' }
    $cl = Find-Exe 'cl.exe' @()
    $cmake = Find-Exe 'cmake.exe' @((Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'))
    $gooseCandidates = @()
    if ($GoosePath) {
        if (-not (Test-Path -LiteralPath $GoosePath -PathType Leaf)) { throw "GoosePath not found: $GoosePath" }
        $gooseCandidates += $GoosePath
    }
    $gooseCandidates += @((Join-Path $root 'goose\build\Release\goose.exe'), (Join-Path $root 'goose\build\goose.exe'), (Join-Path $root 'goose.exe'))
    $goose = Find-Exe 'goose.exe' $gooseCandidates
    $roots = @($VcpkgRoot, $env:VCPKG_ROOT, (Join-Path $vs 'VC\vcpkg'), 'D:\Programs\vcpkg')
    $vroot = $null
    foreach ($r in $roots) {
        if ($r -and (Test-Path -LiteralPath (Join-Path $r 'vcpkg.exe') -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $r 'scripts\buildsystems\vcpkg.cmake') -PathType Leaf)) { $vroot = (Resolve-Path -LiteralPath $r).Path; break }
    }
    if (-not $vroot) { throw 'vcpkg not found. Supply -VcpkgRoot with the installed directory.' }
    $env:VCPKG_ROOT = $vroot
    Write-Host "  Goose: $goose"
    Write-Host "  MSVC:  $cl"
    Write-Host "  vcpkg: $vroot"
    Write-Host '[3/6] Checking and generating Goose C source' -ForegroundColor Cyan
    Run-Native $goose @('check','zlauncher.goose')
    $stage = Join-Path $root ('.zl-build-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage | Out-Null
    $generated = Join-Path $stage 'launcher.c'
    Run-Native $goose @('--standalone','-O2','-o',$generated,'zlauncher.goose')
    if (-not (Test-Path -LiteralPath $generated -PathType Leaf)) { throw 'Goose did not generate launcher.c.' }
    Write-Host '[4/6] Building native installer DLL' -ForegroundColor Cyan
    $build = Join-Path $root 'build-native'
    $toolchain = Join-Path $vroot 'scripts\buildsystems\vcpkg.cmake'
    Run-Native $cmake @('-S',$root,'-B',$build,'-G','Visual Studio 17 2022','-A','x64',"-DCMAKE_TOOLCHAIN_FILE=$toolchain",'-DVCPKG_TARGET_TRIPLET=x64-windows-static')
    Run-Native $cmake @('--build',$build,'--config','Release')
    $dll = Join-Path $build 'Release\zl-install.dll'
    if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) { throw "DLL not found: $dll" }
    Write-Host '[5/6] Compiling native launcher' -ForegroundColor Cyan
    Push-Location -LiteralPath $stage
    try {
        Run-Native $cl @('/nologo','/O2','/MT','/GL','/Gy','/Gw',$generated,(Join-Path $root 'zlauncher_win.c'),'/Fe:zlauncher.exe','bcrypt.lib','/link','/LTCG','/OPT:REF','/OPT:ICF','/STACK:16777216')
    } finally { Pop-Location }
    $exe = Join-Path $stage 'zlauncher.exe'
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'MSVC did not generate zlauncher.exe.' }
    Write-Host '[6/6] Publishing binaries' -ForegroundColor Cyan
    Copy-Item -LiteralPath $dll -Destination (Join-Path $root 'zl-install.dll') -Force
    Copy-Item -LiteralPath $exe -Destination (Join-Path $root 'zlauncher.exe') -Force
    Get-Item -LiteralPath @((Join-Path $root 'zlauncher.exe'),(Join-Path $root 'zl-install.dll'),(Join-Path $root 'window-lock.jar')) | Select-Object Name,@{N='Size (KB)';E={[Math]::Round($_.Length/1KB,2)}} | Format-Table -AutoSize
    if ($Package) { & (Join-Path $root 'package-portable.ps1') -ProjectDir $root }
    $success = $true
} finally {
    if ($stage -and (Test-Path -LiteralPath $stage)) { Remove-Item -LiteralPath $stage -Recurse -Force }
    Pop-Location
}
if ($success) { Write-Host 'Build completed. Temporary launcher artifacts removed.' -ForegroundColor Green }
