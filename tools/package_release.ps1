[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d+\.\d+\.\d+(?:-dev)?$')]
    [string]$Version,
    [string]$Commitish = 'HEAD',
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\release-artifacts'),
    [string]$FirmwareBin,
    [string]$DesktopExe,
    [string]$AndroidApk
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$resolvedOutput = [System.IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $resolvedOutput | Out-Null

$sourceArchive = Join-Path $resolvedOutput "EVO-OS-$Version-source.zip"
& git -C $repositoryRoot archive --format=zip --output=$sourceArchive $Commitish
if ($LASTEXITCODE -ne 0) { throw "git archive failed for $Commitish" }

$binaryInputs = @(
    @{ Source = $FirmwareBin; Name = 'firmware.bin' },
    @{ Source = $DesktopExe; Name = 'EVO Desktop.exe' },
    @{ Source = $AndroidApk; Name = 'EvoWatch.apk' }
) | Where-Object { -not [string]::IsNullOrWhiteSpace($_.Source) }

if ($AndroidApk -and [System.IO.Path]::GetFileName($AndroidApk) -match '(?i)unsigned|debug') {
    throw 'AndroidApk must be a signed release APK, not debug/unsigned output'
}

if ($binaryInputs.Count -gt 0) {
    $binaryDirectory = Join-Path $resolvedOutput "EVO-OS-$Version-binaries"
    New-Item -ItemType Directory -Force -Path $binaryDirectory | Out-Null
    $hashLines = foreach ($item in $binaryInputs) {
        $source = (Resolve-Path -LiteralPath $item.Source).Path
        $destination = Join-Path $binaryDirectory $item.Name
        Copy-Item -LiteralPath $source -Destination $destination -Force
        $hash = Get-FileHash -LiteralPath $destination -Algorithm SHA256
        "$($hash.Hash.ToLowerInvariant()) *$($item.Name)"
    }
    Set-Content -LiteralPath (Join-Path $binaryDirectory 'SHA256SUMS.txt') `
        -Value $hashLines -Encoding ascii
}

Write-Output "SOURCE_ARCHIVE=$sourceArchive"
if ($binaryInputs.Count -gt 0) { Write-Output "BINARIES_DIRECTORY=$binaryDirectory" }
