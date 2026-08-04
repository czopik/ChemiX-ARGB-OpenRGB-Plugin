param(
    [string]$DllPath = "$(Split-Path -Parent $PSScriptRoot)\build\ChemiXARGBPlugin\ChemiXARGBPlugin.dll",
    [string]$PluginDirectory = "$env:APPDATA\OpenRGB\plugins"
)

$ErrorActionPreference = 'Stop'

if(-not (Test-Path -LiteralPath $DllPath)) {
    throw "Plugin DLL not found: $DllPath. Run build.ps1 first."
}

New-Item -ItemType Directory -Path $PluginDirectory -Force | Out-Null
$destination = Join-Path $PluginDirectory 'ChemiXARGBPlugin.dll'
Copy-Item -LiteralPath $DllPath -Destination $destination -Force
Write-Host "Installed: $destination"
Write-Host 'Restart OpenRGB. New plugins are enabled by default; verify it under Settings -> Plugins.'
