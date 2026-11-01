<#
.SYNOPSIS
Build the ReviveXR fork (x64) and install it for the OcuFrame launcher.

.DESCRIPTION
vcpkg can't build in a path with spaces, and MSVC hits the 260-character path limit in deep vcpkg
build trees, so the build runs through a drive letter mapped onto the folder that holds this
repository and vcpkg. The mapping is per Windows session; "subst <letter>: /d" removes it.

Missing dependencies are set up first: vcpkg is cloned next to the repository, and the Oculus PC
SDK headers are downloaded from Meta (the same package Revive's CI uses).
#>
param(
    [ValidateSet('Release', 'Debug')][string]$Configuration = 'Release',
    [switch]$NoInstall
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$workspace = Split-Path $repo -Parent
$repoName = Split-Path $repo -Leaf

# Reuse a mapping that already points at the workspace, otherwise take a free letter.
$letter = $null
foreach ($line in (subst)) {
    if ($line -match '^([A-Z]):\\: => (.+)$' -and $Matches[2].TrimEnd('\') -eq $workspace.TrimEnd('\')) { $letter = $Matches[1] }
}
if (-not $letter) {
    $used = (Get-PSDrive -PSProvider FileSystem).Name
    $letter = 'X', 'W', 'V', 'T', 'R', 'Q', 'P' | Where-Object { $_ -notin $used } | Select-Object -First 1
    if (-not $letter) { throw 'No free drive letter to map the build folder onto.' }
    subst "${letter}:" $workspace
    Write-Host "Mapped ${letter}: to $workspace"
}
$short = "${letter}:"

$vcpkg = "$short\vcpkg"
if (-not (Test-Path "$vcpkg\vcpkg.exe")) {
    Write-Host 'Setting up vcpkg next to the repository'
    if (-not (Test-Path $vcpkg)) { git -c core.longpaths=true clone --depth 1 https://github.com/microsoft/vcpkg.git $vcpkg }
    & "$vcpkg\bootstrap-vcpkg.bat" -disableMetrics
}

$sdkHeaders = "$short\$repoName\Externals\LibOVR\Include\OVR_CAPI.h"
if (-not (Test-Path $sdkHeaders)) {
    Write-Host 'Downloading the Oculus PC SDK headers from Meta'
    $zip = Join-Path $env:TEMP 'ovr_sdk_win.zip'
    Invoke-WebRequest 'https://securecdn.oculus.com/binaries/download/?id=4377593722298679' -OutFile $zip -UseBasicParsing
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($entry in $archive.Entries | Where-Object { $_.FullName -match '^LibOVR/(Include|Shim)/' -and $_.Name }) {
            $target = Join-Path "$short\$repoName\Externals" ($entry.FullName -replace '/', '\')
            New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true)
        }
    } finally { $archive.Dispose() }
    Remove-Item $zip
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild not found; install Visual Studio 2022 or its Build Tools with the C++ workload.' }

& $msbuild "$short\$repoName\Revive.sln" '/t:Revive;ReviveXR;ReviveInjector' "/p:Configuration=$Configuration" /p:Platform=x64 /m /nologo /v:minimal /nodeReuse:false
if ($LASTEXITCODE) { throw "Build failed (exit code $LASTEXITCODE)." }

if (-not $NoInstall -and $Configuration -eq 'Release') { & (Join-Path $PSScriptRoot 'launcher\ocuframe.ps1') install }
