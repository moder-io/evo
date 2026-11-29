#Requires -RunAsAdministrator
param(
  [Parameter(Mandatory)] [string]$Executable,
  [ValidateRange(1024, 65535)] [int]$Port = 9443
)
$ErrorActionPreference = "Stop"
$ruleName = "EVO Desktop Agent (Private LAN)"
$resolved = (Resolve-Path -LiteralPath $Executable).Path
$privateProfile = Get-NetConnectionProfile | Where-Object {
  $_.NetworkCategory -eq 'Private' -and $_.IPv4Connectivity -ne 'Disconnected'
} | Select-Object -First 1
if (-not $privateProfile) { throw "No active Private network profile; firewall rule was not created." }
Get-NetFirewallRule -DisplayName $ruleName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
New-NetFirewallRule -DisplayName $ruleName -Description "EVO Watch to EVO Desktop HTTP LAN" `
  -Direction Inbound -Action Allow -Enabled True -Profile Private -Protocol TCP `
  -LocalPort $Port -RemoteAddress LocalSubnet -Program $resolved | Out-Null
Write-Host "Firewall ready: TCP $Port, Private profile, LocalSubnet only."
