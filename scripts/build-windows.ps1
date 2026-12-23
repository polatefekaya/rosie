# Build script for Rosie on Windows 10/11 (MSVC / Clang / MinGW + Vulkan llama.cpp + libmtmd)
# Usage:
#   .\scripts\build-windows.ps1                          # builds rosie_core_tests.exe + rosie.exe (UI/shell check)
#   .\scripts\build-windows.ps1 -LlamaDir C:\llama-cpp   # full unified Gemma 4 Audio rosie.exe with Vulkan GPU!
param(
    [string]$LlamaDir = "",
    [string]$BuildType = "Release"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RepoRoot "build-win"

$CmakeArgs = @(
    "-S", $RepoRoot,
    "-B", $BuildDir,
    "-DCMAKE_BUILD_TYPE=$BuildType"
)

if ($LlamaDir -ne "") {
    $CmakeArgs += "-DROSIE_WIN_ENABLE_LLAMA=ON"
    $CmakeArgs += "-DLLAMA_DIR=$LlamaDir"
} else {
    Write-Host "Note: -LlamaDir not specified; building Windows shell & core tests without llama.cpp/libmtmd." -ForegroundColor Yellow
    Write-Host "      Pass -LlamaDir <path-to-llama.cpp-install> for full Gemma 4 Audio GPU inference." -ForegroundColor Yellow
    $CmakeArgs += "-DROSIE_WIN_ENABLE_LLAMA=OFF"
}

cmake @CmakeArgs
cmake --build $BuildDir --config $BuildType --parallel
ctest --test-dir $BuildDir -C $BuildType --output-on-failure

Write-Host "`nBuilt Rosie for Windows in $BuildDir" -ForegroundColor Green
Write-Host "Run: $BuildDir\$BuildType\rosie.exe (or $BuildDir\rosie.exe for MinGW/Ninja)"
