param(
  [string]$Python = "python",
  [string]$Output = (Join-Path $PSScriptRoot "dist")
)
$ErrorActionPreference = "Stop"
$generated = Join-Path $PSScriptRoot "generated"
$icon = Join-Path $generated "evo-desktop.ico"
$versionInfo = Join-Path $PSScriptRoot "evo_desktop_version_info.txt"
New-Item -ItemType Directory -Force -Path $generated | Out-Null
& $Python (Join-Path $PSScriptRoot "tools\create_evo_icon.py") $icon
if ($LASTEXITCODE -ne 0) { throw "EVO icon generation failed" }
$work = Join-Path $env:TEMP "EVODesktopPyInstallerBuild"
$spec = Join-Path $env:TEMP "EVODesktopPyInstallerSpec"
& $Python -m PyInstaller --noconfirm --clean --windowed --onefile `
  --name "EVO Desktop" --paths $PSScriptRoot `
  --collect-all pystray --collect-all PIL `
  --icon $icon --version-file $versionInfo --distpath $Output --workpath $work --specpath $spec `
  (Join-Path $PSScriptRoot "evo_desktop_app.pyw")
if ($LASTEXITCODE -ne 0) { throw "PyInstaller failed" }
Write-Host "Created $(Join-Path $Output 'EVO Desktop.exe')"
