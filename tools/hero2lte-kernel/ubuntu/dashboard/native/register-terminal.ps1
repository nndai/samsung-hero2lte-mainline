param(
    [Parameter(Mandatory)][string]$HostKey,
    [ipaddress]$WifiAddress,
    [string]$IdentityFile = (Join-Path $env:USERPROFILE '.ssh\id_rsa')
)

$ErrorActionPreference = 'Stop'
if ($HostKey -cnotmatch '^ssh-ed25519 [A-Za-z0-9+/=]+$') { throw 'Expected verified device host key' }
if ($WifiAddress -and $WifiAddress.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { throw 'Expected an IPv4 Wi-Fi address' }
$wt = (Get-Command wt.exe).Source
$ssh = (Get-Command ssh.exe).Source
$powershell = Join-Path ([Environment]::GetFolderPath('System')) 'WindowsPowerShell\v1.0\powershell.exe'
if (-not (Test-Path -LiteralPath $powershell -PathType Leaf)) { throw 'Windows PowerShell is missing' }
if (-not (Test-Path -LiteralPath $IdentityFile -PathType Leaf)) { throw 'Windows SSH identity is missing' }
$key = (Resolve-Path -LiteralPath $IdentityFile).ProviderPath

$settings = Join-Path $env:USERPROFILE '.ss7e'
New-Item -ItemType Directory -Force -Path $settings | Out-Null
$knownHosts = Join-Path $settings 'known_hosts'
$launcher = Join-Path $settings 'open-terminal.ps1'
$addresses = @('ss7e-ubuntu.local', '192.168.77.2')
if ($WifiAddress) { $addresses += $WifiAddress.ToString() }
Set-Content -LiteralPath $knownHosts -Encoding ascii -Value @(
    foreach ($address in $addresses) { "$address $HostKey" }
)

$options = @('-4', '-o', 'BatchMode=yes', '-o', 'IdentitiesOnly=yes', '-o', 'StrictHostKeyChecking=yes',
    '-o', ('UserKnownHostsFile=' + $knownHosts), '-o', 'ConnectTimeout=4', '-i', $key)
$verified = $false
foreach ($address in $addresses) {
    $target = 'ss7e@' + $address
    $result = & $ssh @options $target id -un 2>$null
    if ($LASTEXITCODE -eq 0 -and $result -eq 'ss7e') { $verified = $true; break }
}
if (!$verified) { throw 'SSH preflight failed on USB and Wi-Fi' }
Set-Content -LiteralPath (Join-Path $settings 'terminal-identity.txt') -Encoding UTF8 -Value $key
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'open-terminal.ps1') -Destination $launcher

foreach ($protocol in 'ss7e-terminal', 'ss7e-terminal-usb') {
    $scheme = 'HKCU:\Software\Classes\' + $protocol
    New-Item -Path "$scheme\shell\open\command" -Force | Out-Null
    Set-Item -LiteralPath $scheme -Value 'URL:SS7E Windows Terminal'
    New-ItemProperty -LiteralPath $scheme -Name 'URL Protocol' -Value '' -Force | Out-Null
    # The browser supplies no command arguments or SSH destination.
    $command = '"{0}" new-tab --title "S7 edge" "{1}" -NoProfile -File "{2}"' -f $wt, $powershell, $launcher
    if ($protocol -eq 'ss7e-terminal-usb') { $command += ' -UsbOnly' }
    Set-Item -LiteralPath "$scheme\shell\open\command" -Value $command
}
Write-Output 'PASS verified SSH login and registered the Windows Terminal link'
