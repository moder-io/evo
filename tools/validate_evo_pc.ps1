param(
  [Parameter(Mandatory)] [ValidatePattern('^http://')] [string]$BaseUrl,
  [Parameter(Mandatory)] [string]$ReadTokenFile,
  [string]$ExpectedHostname = ""
)
$ErrorActionPreference = "Stop"
$tokenPath = (Resolve-Path -LiteralPath $ReadTokenFile).Path
$token = [IO.File]::ReadAllText($tokenPath).Trim()
if ($token.Length -lt 32 -or $token.Length -gt 192) { throw "Invalid read token file" }
$uri = [Uri]$BaseUrl
$tcp = [Net.Sockets.TcpClient]::new()
try {
  $connect = $tcp.ConnectAsync($uri.Host, $uri.Port)
  if (-not $connect.Wait(5000) -or -not $tcp.Connected) { throw "Agent port is not reachable" }
} finally { $tcp.Dispose() }

$curl = Get-Command curl.exe -ErrorAction Stop
function Invoke-EvoCurl([string]$Authorization = "") {
  $arguments = @('--silent', '--show-error', '--max-time', '10',
    '--write-out', "`n%{http_code}", "$BaseUrl/api/v1/status")
  if ($Authorization) {
    $configuration = "header = `"Authorization: Bearer $Authorization`""
    $output = $configuration | & $curl.Source --config - @arguments
  } else {
    $output = & $curl.Source @arguments
  }
  if ($LASTEXITCODE -ne 0) { throw "HTTP validation failed (curl exit $LASTEXITCODE)" }
  $lines = @($output)
  if ($lines.Count -lt 1) { throw "Empty HTTP response" }
  return @{ Status = [int]$lines[-1]; Body = ($lines[0..([Math]::Max(0, $lines.Count - 2))] -join "`n") }
}
try {
  $unauthenticated = Invoke-EvoCurl
  if ($unauthenticated.Status -ne 401) { throw "Without token expected 401, got $($unauthenticated.Status)" }
  $response = Invoke-EvoCurl $token
  if ($response.Status -ne 200) { throw "Read token expected 200, got $($response.Status)" }
  $payload = $response.Body | ConvertFrom-Json
  if ($payload.schema -ne 1 -or $payload.device.type -ne 'pc') { throw "Unexpected EVO Protocol payload" }
  foreach ($field in @('cpu_percent', 'memory_percent', 'disk', 'uptime_seconds', 'hostname', 'volume_percent', 'network')) {
    if ($payload.telemetry.PSObject.Properties.Name -notcontains $field) { throw "Missing telemetry field: $field" }
  }
  if ($ExpectedHostname -and $payload.telemetry.hostname -ne $ExpectedHostname) { throw "Unexpected hostname" }
  Write-Host "DESKTOP_AGENT=RUNNING"
  Write-Host "PORT=ACCESSIBLE"
  Write-Host "TRANSPORT=HTTP"
  Write-Host "NO_TOKEN=401"
  Write-Host "READ_TOKEN=200"
  Write-Host "TELEMETRY=PRESENT"
  Write-Host "WATCH_URL=$BaseUrl"
  Write-Host "DESTRUCTIVE_ACTIONS=NOT_EXECUTED"
} finally {
  $token = $null
}
