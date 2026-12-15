# Windows PowerShell 5.1 or PowerShell 7. Use a receiver on your own LAN.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [System.Net.IPAddress]$Address,
    [ValidateSet('status','free','version')]
    [string]$Command = 'status'
)

$ErrorActionPreference = 'Stop'
if ($Address.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) {
    throw 'Supply the current IPv4 address of your receiver.'
}
$base = "http://$Address"
$options = @{ TimeoutSec = 8; MaximumRedirection = 0; ErrorAction = 'Stop' }
if ($PSVersionTable.PSVersion.Major -ge 7) { $options.NoProxy = $true }

$secret = Read-Host 'Receiver password (trusted LAN only)' -AsSecureString
$credential = [System.Net.NetworkCredential]::new('', $secret)
$null = Invoke-WebRequest "$base/login" -Method Post -ContentType 'text/plain; charset=utf-8' -Headers @{'X-OLED'='1'} -Body ([Text.Encoding]::UTF8.GetBytes($credential.Password)) -SessionVariable receiverSession -UseBasicParsing @options
Remove-Variable secret,credential
$options.WebSession = $receiverSession
$state = Invoke-RestMethod -Uri "$base/status.json" @options
if ($state.project_name -ne 'Squeezelite-ESP32' -or $state.recovery -ne 0) {
    throw 'Expected a running Squeezelite-ESP32 application.'
}
if ($Command -eq 'status') {
    $state | Select-Object version, uptime_s, reset_reason, airplay_state, airplay_last_end, disconnect_count, rssi
    return
}

# One command only. Reading messages consumes entries from the web UI queue.
$Command = $Command.ToLowerInvariant()
$body = @{ command = $Command } | ConvertTo-Json -Compress
$ack = Invoke-RestMethod -Uri "$base/commands.json" -Method Post -ContentType 'application/json' -Body $body @options
if ($ack.Result -ne 'Success') { throw 'The command was not accepted.' }
for ($attempt = 0; $attempt -lt 8; $attempt++) {
    Start-Sleep -Milliseconds 250
    $messages = Invoke-RestMethod -Uri "$base/messages.json" @options
    $reply = $messages | Where-Object {
        $_.message -match "^$Command\r?\n" -and
        ($null -eq $_.sent_time -or $null -eq $state.uptime_s -or $_.sent_time -ge ([long]$state.uptime_s * 1000))
    } | Select-Object -Last 1
    if ($reply) {
        $value = ($reply.message -split '\r?\n',2)[1].Trim()
        if ($Command -eq 'free') { "Free heap: $value bytes" } else { $value }
        return
    }
}
Write-Warning 'Command accepted, no reply captured. Close the main settings page before trying again.'
