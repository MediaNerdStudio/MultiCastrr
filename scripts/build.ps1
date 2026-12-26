param([switch]$Test, [switch]$Package)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$qt = if ($env:QT_ROOT) { $env:QT_ROOT } elseif (Test-Path "$root\tools\Qt\6.8.3\msvc2022_64") { "$root\tools\Qt\6.8.3\msvc2022_64" } else { 'C:\Qt\6.11.2\msvc2022_64' }
if (-not (Test-Path "$qt\bin\windeployqt.exe")) { throw 'Qt SDK not found. Set QT_ROOT to your MSVC x64 Qt SDK.' }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$version = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion
if (-not $version) { throw 'Visual Studio C++ build tools are required.' }
$generator = if ($version.StartsWith('18.')) { 'Visual Studio 18 2026' } else { 'Visual Studio 17 2022' }
& cmake -S $root -B "$root\build-msvc" -G $generator -A x64 "-DCMAKE_PREFIX_PATH=$qt"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& cmake --build "$root\build-msvc" --config Release --parallel
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$qt\bin\windeployqt.exe" --release --no-translations --no-opengl-sw "$root\build-msvc\Release\MultiCastrr.exe"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$env:Path = "$qt\bin;$env:Path"
if ($Test) {
    & ctest --test-dir "$root\build-msvc" -C Release --output-on-failure
    $result = $LASTEXITCODE
    if (Test-Path "$root\build-msvc\test-results.txt") { Get-Content "$root\build-msvc\test-results.txt" }
    if ($result) { exit $result }
}
if ($Package) {
    $destination = "$root\dist\MultiCastrr-0.1.0-win64"
    New-Item -ItemType Directory -Force $destination | Out-Null
    Copy-Item "$root\build-msvc\Release\MultiCastrr.exe" $destination -Force
    & "$qt\bin\windeployqt.exe" --release --no-translations --no-opengl-sw "$destination\MultiCastrr.exe"
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $ffmpeg = Get-Command ffmpeg.exe -ErrorAction SilentlyContinue
    $ffmpegPath = if ($ffmpeg) { $ffmpeg.Source } elseif (Test-Path 'C:\ffmpeg\bin\ffmpeg.exe') { 'C:\ffmpeg\bin\ffmpeg.exe' } else { throw 'FFmpeg must be installed to create a portable package.' }
    $ffmpegDirectory = New-Item -ItemType Directory -Force "$destination\ffmpeg"
    Copy-Item $ffmpegPath $ffmpegDirectory -Force
    Compress-Archive -Path "$destination\*" -DestinationPath "$root\dist\MultiCastrr-0.1.0-win64.zip" -Force
    Write-Host "Portable build: $destination\MultiCastrr.exe"
    Write-Warning 'Before distributing publicly, include all applicable Qt, PortAudio, ASIO SDK and FFmpeg licenses, notices and required source/offers. The local FFmpeg build may be GPL.'
}
