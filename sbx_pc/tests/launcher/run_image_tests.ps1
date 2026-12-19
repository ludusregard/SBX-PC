# Installs from real disc images and compares each install with the expected
# hashes in tests\launcher\expected (paths, sizes, hashes: no game content).
# The first run, with no expected file yet, writes it for review. With both
# discs, the image map an ITC install builds must be SBX's (same hash).
#
#   run_image_tests.ps1 -Launcher <sbx.exe> -Work <scratch folder>
#                       [-SbxImage <image>] [-ItcImage <image>]
#
# Each install copies about 3 GB into the scratch folder; it's removed after.

param(
    [Parameter(Mandatory = $true)][string]$Launcher,
    [Parameter(Mandatory = $true)][string]$Work,
    [string]$SbxImage,
    [string]$ItcImage
)

$ErrorActionPreference = 'Stop'
$Expected = Join-Path $PSScriptRoot 'expected'
New-Item -ItemType Directory -Force -Path $Expected | Out-Null
$failed = 0
$imageHash = @{}

function Run-Case([string]$Name, [string[]]$Images) {
    $game = Join-Path $Work "case_$Name"
    if (Test-Path $game) { Remove-Item -Recurse -Force $game }
    Write-Host "== $Name"
    foreach ($image in $Images) {
        & $Launcher --install $image --game $game
        if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: install from $image"; return $false }
    }
    $want = Join-Path $Expected "$Name.xml"
    if (-not (Test-Path $want)) {
        & $Launcher --write-expected $want --game $game
        Write-Host "Wrote ${want}: review it and add it to the repo."
        $ok = $LASTEXITCODE -eq 0
    } else {
        & $Launcher --expect $want --game $game
        $ok = $LASTEXITCODE -eq 0
    }
    $image = Join-Path $game 'ASSETS\IMAGE\SBX.image'
    if (Test-Path $image) { $imageHash[$Name] = (Get-FileHash -Algorithm SHA256 $image).Hash }
    Remove-Item -Recurse -Force $game
    return $ok
}

if ($SbxImage) { if (-not (Run-Case 'sbx' @($SbxImage))) { $failed++ } }
if ($ItcImage) { if (-not (Run-Case 'itc' @($ItcImage))) { $failed++ } }
if ($SbxImage -and $ItcImage) {
    # The second disc on top of the first: the shared files must end up the same either way.
    if (-not (Run-Case 'itc_then_sbx' @($ItcImage, $SbxImage))) { $failed++ }
    if (-not (Run-Case 'sbx_then_itc' @($SbxImage, $ItcImage))) { $failed++ }
}

if ($imageHash.ContainsKey('sbx') -and $imageHash.ContainsKey('itc')) {
    # The golden check: ITC's install builds SBX's image map, byte for byte.
    if ($imageHash['sbx'] -ne $imageHash['itc']) { Write-Host 'FAILED: the image map from ITC differs from SBX''s'; $failed++ }
    else { Write-Host 'The image map from ITC is SBX''s.' }
}

if ($failed) { Write-Host "$failed image tests failed"; exit 1 }
Write-Host 'Image tests passed.'
