param([switch]$UsbOnly)

$ssh = (Get-Command ssh.exe).Source
$settings = Split-Path -Parent $PSCommandPath
$identity = Join-Path $settings 'terminal-identity.txt'
$key = if (Test-Path -LiteralPath $identity) {
    Get-Content -LiteralPath $identity -Encoding UTF8 -TotalCount 1
} else {
    Join-Path $env:USERPROFILE '.ssh\id_rsa'
}
$knownHosts = Join-Path $settings 'known_hosts'
$options = @('-4', '-o', 'IdentitiesOnly=yes', '-o', 'StrictHostKeyChecking=yes',
    '-o', ('UserKnownHostsFile=' + $knownHosts), '-o', 'ConnectTimeout=4', '-i', $key)

$addresses = @('ss7e-ubuntu.local', '192.168.77.2') + @(Get-Content -LiteralPath $knownHosts | ForEach-Object {
    if ($_ -match '^(\d{1,3}(?:\.\d{1,3}){3})\s+ssh-ed25519\s+') { $Matches[1] }
})
if ($UsbOnly) { $addresses = @('192.168.77.2') }
foreach ($address in ($addresses | Select-Object -Unique)) {
    $target = 'ss7e@' + $address
    $result = & $ssh @options -o BatchMode=yes $target id -un 2>$null
    if ($LASTEXITCODE -eq 0 -and $result -eq 'ss7e') {
        & $ssh @options $target
        exit $LASTEXITCODE
    }
}

if ($UsbOnly) { Write-Host 'USB SSH failed. Check the data cable and USB network.' }
else { Write-Host 'Could not connect to the S7 edge over USB or Wi-Fi.' }
Read-Host 'Press Enter to close'
