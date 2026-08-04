$openRgbExecutable = 'C:\Program Files\OpenRGB\OpenRGB.exe'
$openRgbArguments = @(
    '--startminimized',
    '--server',
    '--server-host', '0.0.0.0',
    '--server-port', '6742',
    '--noautoconnect'
)

while ($true) {
    $listener = Get-NetTCPConnection -LocalPort 6742 -State Listen -ErrorAction SilentlyContinue
    if (-not $listener) {
        Start-Process -FilePath $openRgbExecutable -ArgumentList $openRgbArguments -WindowStyle Hidden -Wait
    }
    Start-Sleep -Seconds 5
}
