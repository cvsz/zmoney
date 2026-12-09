# Windows 11 Build Script for Thai Video Render Engine (MSVC + vcpkg + FFmpeg)
param(
    [string]$BuildDir = "build-win",
    [string]$Config = "Release",
    [string]$FfmpegRoot = $env:FFMPEG_ROOT,
    [string]$VcpkgRoot = $env:VCPKG_ROOT
)

$ErrorActionPreference = "Stop"

if (-not $FfmpegRoot) {
    $FfmpegRoot = "C:\ffmpeg"
}

$cmakeArgs = @(
    "-B", $BuildDir,
    "-G", "Visual Studio 17 2022",
    "-A", "x64",
    "-DFFMPEG_ROOT=$FfmpegRoot"
)

if ($VcpkgRoot -and (Test-Path "$VcpkgRoot\scripts\buildsystems\vcpkg.cmake")) {
    $cmakeArgs += "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake"
    $cmakeArgs += "-DVCPKG_TARGET_TRIPLET=x64-windows"
}

Write-Host ">>> Configuring CMake for Windows 11 ($Config)..."
cmake @cmakeArgs

Write-Host ">>> Building render_thai_video.exe ($Config)..."
cmake --build $BuildDir --config $Config --parallel

$exePath = Join-Path $BuildDir "$Config\render_thai_video.exe"
if (-not (Test-Path $exePath)) {
    throw "Build finished but binary not found at $exePath"
}
Write-Host "[OK] Built Windows 11 binary: $exePath"
