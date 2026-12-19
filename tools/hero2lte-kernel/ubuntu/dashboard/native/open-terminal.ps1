$ssh = (Get-Command ssh.exe).Source
$key = Join-Path $env:USERPROFILE '.ssh\id_rsa'
$knownHosts = Join-Path (Split-Path -Parent $PSCommandPath) 'known_hosts'
$options = @('-o', 'IdentitiesOnly=yes', '-o', 'StrictHostKeyChecking=yes',
    '-o', ('UserKnownHostsFile=' + $knownHosts), '-o', 'ConnectTimeout=4', '-i', $key)

foreach ($target in 'ss7e@192.168.77.2', 'ss7e@192.168.1.20') {
    $result = & $ssh @options -o BatchMode=yes $target id -un 2>$null
    if ($LASTEXITCODE -eq 0 -and $result -eq 'ss7e') {
        & $ssh @options $target
        exit $LASTEXITCODE
    }
}

Write-Host 'Could not connect to the S7 edge over USB or Wi-Fi.'
Read-Host 'Press Enter to close'
