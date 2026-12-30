# Serve a rows file or a CuttleDB snapshot on this machine:  scripts\run.ps1 docs.rows [PORT]   (snap:FILE works too)
param([Parameter(Mandatory = $true)][string]$Rows, [int]$Port = 8787)
$ErrorActionPreference = "Stop"
$build = Join-Path (Split-Path -Parent $PSScriptRoot) "trine\build"
$names = if ($Rows.StartsWith("snap:")) { @("cuttlesearch-host.exe") } else { @("cuttlesearch-host-nodb.exe", "cuttlesearch-host.exe") }
foreach ($n in $names) {
    $f = Join-Path $build $n
    if (Test-Path $f) { & $f $Rows --http $Port; exit $LASTEXITCODE }
}
Write-Error "not built yet: see Build in README.md"
