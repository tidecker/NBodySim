[CmdletBinding()]
param(
    [ValidateRange(1, [int]::MaxValue)]
    [int]$OutputInterval = 1,
    [switch]$Overwrite
)

$ErrorActionPreference = 'Stop'
$saved = Join-Path $PSScriptRoot 'saved_sim'
if (-not (Test-Path -LiteralPath $saved -PathType Container)) {
    Write-Host 'No saved_sim directory found.'
    return
}
$files = @(Get-ChildItem -LiteralPath $saved -Filter 'trajectory.csv' -File -Recurse)
if ($files.Count -eq 0) {
    Write-Host 'No saved trajectory CSV files found.'
    return
}
$converter = Join-Path $PSScriptRoot 'build/Release/nbody_convert.exe'
if (-not (Test-Path -LiteralPath $converter -PathType Leaf)) {
    throw "Converter not found: $converter. Build the Release configuration first."
}

$converted = $skipped = $failed = 0
for ($i = 0; $i -lt $files.Count; $i++) {
    $source = $files[$i].FullName
    $destination = [IO.Path]::ChangeExtension($source, '.bin')
    Write-Host "[$($i + 1)/$($files.Count)] $source"
    if (-not $Overwrite -and (Test-Path -LiteralPath $destination)) {
        $skipped++
        Write-Host 'Skipped existing binary.'
        continue
    }
    $options = @('--output-interval', $OutputInterval)
    if ($Overwrite) { $options += '--overwrite' }
    & $converter $source @options
    if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $destination -PathType Leaf)) {
        $converted++
    } else {
        $failed++
        Write-Warning "Conversion failed for '$source'."
    }
}
Write-Host "Conversion complete. Verified $converted, skipped $skipped, failed $failed."
if ($failed -ne 0) { exit 1 }
