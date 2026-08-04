param(
    [string]$QtRoot = "$(Split-Path -Parent $PSScriptRoot)\toolchain\Qt\5.15.2\msvc2019_64",
    [string]$VisualStudioRoot = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
)

$ErrorActionPreference = 'Stop'

$qmake = Join-Path $QtRoot 'bin\qmake.exe'
$vcvars = Join-Path $VisualStudioRoot 'VC\Auxiliary\Build\vcvars64.bat'
$project = Join-Path $PSScriptRoot 'ChemiXARGBPlugin.pro'
$buildDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\ChemiXARGBPlugin'

if(-not (Test-Path -LiteralPath $qmake)) {
    throw "qmake not found: $qmake"
}
if(-not (Test-Path -LiteralPath $vcvars)) {
    throw "Visual Studio environment script not found: $vcvars"
}

New-Item -ItemType Directory -Path $buildDir -Force | Out-Null

$command = 'call "{0}" >nul && "{1}" "{2}" -spec win32-msvc "CONFIG+=release" && nmake /NOLOGO' -f $vcvars, $qmake, $project
Push-Location -LiteralPath $buildDir
try {
    & $env:ComSpec /d /c $command
    if($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE"
    }
}
finally {
    Pop-Location
}

$dll = Join-Path $buildDir 'release\ChemiXARGBPlugin.dll'
if(-not (Test-Path -LiteralPath $dll)) {
    $dll = Join-Path $buildDir 'ChemiXARGBPlugin.dll'
}
if(-not (Test-Path -LiteralPath $dll)) {
    throw 'Build completed but ChemiXARGBPlugin.dll was not found.'
}

Write-Host "Build succeeded: $dll"
