param([string]$Iscc = "")
$ErrorActionPreference = "Stop"
if (-not $Iscc) {
  $command = Get-Command ISCC.exe -ErrorAction SilentlyContinue
  if ($command) { $Iscc = $command.Source }
}
if (-not $Iscc) {
  $candidate = Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6\ISCC.exe"
  if (Test-Path -LiteralPath $candidate) { $Iscc = $candidate }
}
if (-not $Iscc -or -not (Test-Path -LiteralPath $Iscc)) {
  throw "Inno Setup 6 (ISCC.exe) is required to build EVO-Desktop-Setup.exe."
}
if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'dist\EVO Desktop.exe'))) {
  & (Join-Path $PSScriptRoot 'build_evo_desktop.ps1')
}
& $Iscc (Join-Path $PSScriptRoot 'EVO-Desktop-Setup.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed" }
Write-Host "Created $(Join-Path $PSScriptRoot 'installer\EVO-Desktop-Setup.exe')"
