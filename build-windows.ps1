[CmdletBinding()]
param(
    [string]$Generator = 'Visual Studio 17 2022',
    [string]$DtapiRoot = $env:DTAPI_ROOT,
    [string]$DtapiInclude = '',
    [string]$DtapiLibrary = '',
    [string]$StreamReaderDirectory = '',
    [switch]$WithoutDekTec,
    [switch]$BuildOnly,
    [string]$CMakePath = ''
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function Invoke-Checked {
    param([string]$Exe,[string[]]$Arguments)
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed with exit code $LASTEXITCODE." }
}
# CMake can be bundled with Visual Studio without being on PATH.
function Find-CMake {
    param([string]$ExplicitPath)
    if ($ExplicitPath) {
        if (-not (Test-Path -LiteralPath $ExplicitPath -PathType Leaf)) {
            throw "CMake executable not found: $ExplicitPath"
        }
        return (Resolve-Path -LiteralPath $ExplicitPath).Path
    }

    $command = Get-Command cmake.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($command) { return $command.Path }

    $programRoots = @(${env:ProgramFiles(x86)}, $env:ProgramFiles, $env:ProgramW6432) |
        Where-Object { $_ } | Select-Object -Unique
    $relative = 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'

    # vswhere also handles custom Visual Studio installation directories.
    $vswhereCommand = Get-Command vswhere.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $vswherePaths = @()
    if ($vswhereCommand) { $vswherePaths += $vswhereCommand.Path }
    foreach ($root in $programRoots) {
        $vswherePaths += Join-Path $root 'Microsoft Visual Studio\Installer\vswhere.exe'
    }
    foreach ($candidate in ($vswherePaths | Select-Object -Unique)) {
        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) { continue }
        $installations = @(& $candidate -all -prerelease -products '*' -property installationPath)
        foreach ($installation in $installations) {
            if (-not $installation) { continue }
            $exe = Join-Path $installation.Trim() $relative
            if (Test-Path -LiteralPath $exe -PathType Leaf) { return $exe }
        }
    }

    # Standard standalone and Visual Studio locations, even without vswhere.
    foreach ($root in $programRoots) {
        $exe = Join-Path $root 'CMake\bin\cmake.exe'
        if (Test-Path -LiteralPath $exe -PathType Leaf) { return $exe }
        foreach ($year in @('2022','2026','2019','18')) {
            foreach ($edition in @('Community','Professional','Enterprise','BuildTools','Insiders','Preview')) {
                $install = Join-Path $root "Microsoft Visual Studio\$year\$edition"
                $exe = Join-Path $install $relative
                if (Test-Path -LiteralPath $exe -PathType Leaf) { return $exe }
            }
        }
    }

    throw @'
CMake was not found on PATH or in Visual Studio.
Open Visual Studio Installer, choose Modify, and enable:
  Desktop development with C++
  C++ CMake tools for Windows
  Windows SDK
Alternatively, provide an existing cmake.exe explicitly with -CMakePath.
'@
}
$cmakeExe = Find-CMake -ExplicitPath $CMakePath
Write-Host "CMake: $cmakeExe"
Invoke-Checked $cmakeExe @('--version')
$cfg = @('-S','.','-B','build','-G',$Generator,'-A','Win32','-DTSREADER_LITE=OFF','-DTSREADER_PRO=OFF')
# Preserve upstream default edition. The published PRO option needs separate
# HASP headers/libraries and license; do not bypass or alter those mechanisms.
if (-not $WithoutDekTec) {
    $roots = @()
    if ($DtapiRoot) { if (-not (Test-Path -LiteralPath $DtapiRoot -PathType Container)) {throw "DTAPI root not found: $DtapiRoot"}; $roots += $DtapiRoot }
    else {
        foreach ($base in @(${env:ProgramFiles(x86)},$env:ProgramFiles,$env:ProgramW6432)) {
            if ($base) {
                $folder = Join-Path $base 'DekTec'
                if (Test-Path -LiteralPath $folder) { $roots += $folder }
            }
        }
    }
    $roots = @($roots | Select-Object -Unique)
    if (-not $DtapiInclude) {
        $headers = @($roots | ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -Filter 'DTAPI.h' -File -ErrorAction SilentlyContinue } | Sort-Object FullName)
        if ($headers.Count -gt 0) { $DtapiInclude = $headers[0].DirectoryName }
    }
    if (-not $DtapiLibrary) {
        $libs = @($roots | ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -Filter 'DTAPIMT.lib' -File -ErrorAction SilentlyContinue })
        # DTAPIMT.lib is the SDK's 32-bit Release /MT name; avoid 64-bit directories.
        $libs = @($libs | Where-Object { $_.FullName -notmatch '[\\/](x64|amd64|win64)[\\/]' } | Sort-Object @{Expression={if ($_.FullName -match '2022|vc17|vs17') {0} elseif ($_.FullName -match '2019|vc16|vs16'){1}else{2}}},FullName)
        if ($libs.Count -gt 0) { $DtapiLibrary = $libs[0].FullName }
    }
    if (-not $DtapiInclude -or -not (Test-Path -LiteralPath (Join-Path $DtapiInclude 'DTAPI.h')) -or -not $DtapiLibrary -or -not (Test-Path -LiteralPath $DtapiLibrary -PathType Leaf)) {
        throw 'Install the DekTec Windows SDK (x86 Release /MT). Then use -DtapiRoot "C:\path\to\SDK" or pass -DtapiInclude and -DtapiLibrary explicitly. To compile only mosaic and StreamReader use -WithoutDekTec.'
    }
    if ([IO.Path]::GetFileName($DtapiLibrary) -notmatch '^DTAPIMT\.lib$') {
        throw 'Select the SDK x86 Release /MT DTAPIMT.lib (not DTAPI64MT.lib, MD, or Debug variants).'
    }
    $DtapiInclude=(Resolve-Path -LiteralPath $DtapiInclude).Path
    $DtapiLibrary=(Resolve-Path -LiteralPath $DtapiLibrary).Path
    Write-Host "DTAPI header: $DtapiInclude"
    Write-Host "DTAPI library: $DtapiLibrary"
    $cfg += @('-DTSREADER_MODERN_DEKTEC=ON',"-DDTAPI_INCLUDE_DIR=$DtapiInclude","-DDTAPI_LIBRARY=$DtapiLibrary")
} else {
    $cfg += '-DTSREADER_MODERN_DEKTEC=OFF'
}
Invoke-Checked $cmakeExe $cfg
Invoke-Checked $cmakeExe @('--build','build','--config','Release','--parallel')
$release=Join-Path $PSScriptRoot 'build\Release'
$required=@('TSReaderPro.exe','TSReader_SourceHelper.dll','TSReader_StreamReader.dll','libfaad2.dll','PEGRPCS.DLL')
if (-not $WithoutDekTec) {$required += 'TSReader_DekTecModern.dll'}
foreach ($file in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $release $file) -PathType Leaf)) { throw "Expected build output missing: $file" }
}
if ($BuildOnly) { Write-Host "Build complete: $release"; return }
# Stage the actual runtime files and source modules in one portable directory.
$dist=Join-Path $PSScriptRoot 'dist'
$sources=Join-Path $dist 'Sources'
New-Item -ItemType Directory -Force -Path $dist,$sources,(Join-Path $dist 'MDPlugins') | Out-Null
$runtimePatterns=@('*.dll','*.bmp','*.png','*.jpg','*.ini','*.lst','*.tmc','*.ico','*.dat','*.t1','*.t2','*.csv','*.manifest','archive-siren.wav','vc1-decoder.exe','TSReader_ArchiveMonitor.exe','LICENSE')
foreach ($pattern in $runtimePatterns) {
    Get-ChildItem -LiteralPath $PSScriptRoot -Filter $pattern -File -ErrorAction SilentlyContinue | Copy-Item -Destination $dist -Force
}
foreach ($directory in @('Sources','Sources_Archive','Forwarders','Satellites')) {
    if (Test-Path -LiteralPath $directory -PathType Container) {
        $dest = if ($directory -eq 'Sources_Archive') { $sources } else { Join-Path $dist $directory }
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        Get-ChildItem -LiteralPath $directory | Copy-Item -Destination $dest -Recurse -Force
    }
}
foreach ($file in $required) {
    $dest=if ($file -in @('TSReader_StreamReader.dll','TSReader_DekTecModern.dll')) {$sources}else{$dist}
    Copy-Item -LiteralPath (Join-Path $release $file) -Destination $dest -Force
}
if ($WithoutDekTec -and (Test-Path -LiteralPath (Join-Path $sources 'TSReader_DekTecModern.dll'))) {
    Write-Warning 'An existing modern DekTec DLL remains in dist\Sources from a previous build; it was not rebuilt in this run.'
}
# StreamReader is now loaded directly into the x86 TSReader process.
# The vendor DLL belongs beside TSReaderPro.exe, not in Sources.
$srPath = Join-Path $dist 'StreamReader.dll'
if ($StreamReaderDirectory) {
    $srInput = Join-Path $StreamReaderDirectory 'StreamReader.dll'
    if (-not (Test-Path -LiteralPath $srInput -PathType Leaf)) {
        throw 'StreamReaderDirectory must contain the 32-bit native StreamReader.dll (not just streamreader.exe).'
    }
    if ((Resolve-Path -LiteralPath $srInput).Path -ne $srPath) {
        Copy-Item -LiteralPath $srInput -Destination $srPath -Force
    }
}
if (Test-Path -LiteralPath $srPath -PathType Leaf) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($srPath))
    try {
        if ($reader.ReadUInt16() -ne 0x5a4d) { throw 'StreamReader.dll is not a Windows PE file.' }
        $reader.BaseStream.Position = 0x3c
        $reader.BaseStream.Position = $reader.ReadUInt32()
        if ($reader.ReadUInt32() -ne 0x00004550 -or $reader.ReadUInt16() -ne 0x014c) {
            throw 'StreamReader.dll must be an x86 (32-bit) Windows DLL.'
        }
        $reader.BaseStream.Position += 18
        if ($reader.ReadUInt16() -ne 0x010b) { throw 'StreamReader.dll must be PE32, not PE32+.' }
    } finally { $reader.Dispose() }
    Write-Host "Native x86 StreamReader DLL: $srPath"
} else {
    Write-Warning 'TBS runtime not installed: copy 32-bit StreamReader.dll beside dist\TSReaderPro.exe (or into the source root before building). No CLI is needed.'
}
Write-Host "Build complete. Run: $dist\TSReaderPro.exe"
