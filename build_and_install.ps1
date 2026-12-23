# Builds Release|x64 VaalTempleRush.dll locally and installs it to Exile-UI-main.
param(
    [string]$TargetRoot = 'E:\1\Exile-UI-main'
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) {
    throw 'MSBuild not found.'
}

Push-Location $root
try {
    & $msbuild 'VaalTempleRush.vcxproj' /p:Configuration=Release /p:Platform=x64 /m /v:minimal
    if ($LASTEXITCODE -ne 0) { throw 'MSBuild failed' }

    $dst = Join-Path $TargetRoot 'Plugins/VaalTempleRush'
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    Copy-Item 'x64/Release/VaalTempleRush.dll' $dst -Force
    Write-Host "Installed updated VaalTempleRush.dll -> $dst" -ForegroundColor Green
} finally {
    Pop-Location
}
