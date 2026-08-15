$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root "build"
$release = Join-Path $root "release"

cmake -S $root -B $build -A x64
cmake --build $build --config Release
ctest --test-dir $build -C Release --output-on-failure

New-Item -ItemType Directory -Force -Path $release | Out-Null
Get-ChildItem $release -File | Where-Object {
    $_.Name -like "TalkFade*.exe" -or $_.Name -eq "SHA256SUMS.txt"
} | Remove-Item -Force
Copy-Item (Join-Path $build "Release\TalkFade.exe") $release -Force

$makeNsisPath = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
if (-not $makeNsisPath) {
    $candidate = "${env:ProgramFiles(x86)}\NSIS\makensis.exe"
    if (Test-Path $candidate) { $makeNsisPath = $candidate }
}

if ($makeNsisPath) {
    & $makeNsisPath "/DAPP_EXE=$(Join-Path $release 'TalkFade.exe')" "/DOUTPUT_DIR=$release" "/DAPP_ICON=$(Join-Path $root 'resources\TalkFade.ico')" (Join-Path $root "installer\TalkFade.nsi")
}

Get-ChildItem $release -File | Where-Object Name -ne "SHA256SUMS.txt" | ForEach-Object {
    $hash = Get-FileHash $_.FullName -Algorithm SHA256
    "$($hash.Hash)  $($_.Name)"
} | Set-Content (Join-Path $release "SHA256SUMS.txt")

Write-Host "Release files: $release"
