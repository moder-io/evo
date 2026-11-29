#Requires -RunAsAdministrator
$ErrorActionPreference = "Stop"
Get-NetFirewallRule -DisplayName "EVO Desktop Agent (Private LAN)" -ErrorAction SilentlyContinue | Remove-NetFirewallRule
Write-Host "EVO Desktop firewall rule removed."
