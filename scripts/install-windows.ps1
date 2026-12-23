# One-Command Zero-Ollama Installer for Rosie on Windows 10/11
#
# Installs the portable Rosie bundle (`rosie.exe` + Vulkan llama.cpp/libmtmd DLLs) into
# %LOCALAPPDATA%\Rosie and downloads Gemma 4 Audio directly from Hugging Face (ggml-org)
# into %LOCALAPPDATA%\rosie\models\ — NO Ollama, NO Python, NO Visual Studio required!
#
# Usage:
#   .\install.ps1                  # interactive model choice (E4B vs E2B) + shortcuts
#   .\install.ps1 -Model e4b       # install Gemma 4 E4B (best quality, ~6.5 GB)
#   .\install.ps1 -Model e2b       # install Gemma 4 E2B (fastest / 8 GB GPU, ~4.2 GB)
#   .\install.ps1 -AutoStart       # also start Rosie automatically when Windows logs in
param(
    [ValidateSet("", "e4b", "e2b")]
    [string]$Model = "",
    [switch]$AutoStart
)

$ErrorActionPreference = "Stop"
$BundleDir  = $PSScriptRoot
$InstallDir = Join-Path $env:LOCALAPPDATA "Rosie"
$ModelsDir  = Join-Path $env:LOCALAPPDATA "rosie\models"
$ConfigDir  = Join-Path $env:APPDATA "rosie"
$ConfigPath = Join-Path $ConfigDir "config.toml"

Write-Host "`n============================================" -ForegroundColor Cyan
Write-Host "  Rosie for Windows — Zero-Dependency Setup" -ForegroundColor Cyan
Write-Host "============================================`n" -ForegroundColor Cyan

if ($Model -eq "") {
    Write-Host "Choose your local Gemma 4 Audio model (runs 100% offline on GPU via Vulkan):"
    Write-Host "  [1] Gemma 4 E4B (Recommended for 12-16 GB GPU — best accuracy & punctuation, ~6.5 GB)"
    Write-Host "  [2] Gemma 4 E2B (Recommended for 8 GB GPU / laptops — fastest, ~4.2 GB)"
    $choice = Read-Host "Select [1/2] (default 1)"
    if ($choice -eq "2") { $Model = "e2b" } else { $Model = "e4b" }
}

New-Item -ItemType Directory -Force -Path $InstallDir, $ModelsDir, $ConfigDir | Out-Null

# 1. Copy rosie.exe and bundled llama/mtmd/ggml-vulkan DLLs
$exeSrc = Join-Path $BundleDir "rosie.exe"
if (-not (Test-Path $exeSrc)) {
    $altSrc = Join-Path (Split-Path -Parent $BundleDir) "build-win\Release\rosie.exe"
    if (Test-Path $altSrc) { $BundleDir = Split-Path -Parent $altSrc; $exeSrc = $altSrc }
}
if (-not (Test-Path $exeSrc)) {
    Write-Error "rosie.exe not found next to install.ps1! Download rosie-windows-x64.zip from GitHub Releases or run build-windows.ps1 first."
    exit 1
}

Copy-Item $exeSrc "$InstallDir\rosie.exe" -Force
Get-ChildItem -Path $BundleDir -Filter "*.dll" | ForEach-Object {
    Copy-Item $_.FullName "$InstallDir\" -Force
}
$wakeSrc = Join-Path $BundleDir "models\wake"
if (Test-Path $wakeSrc) {
    $wakeDst = Join-Path $ModelsDir "wake"
    New-Item -ItemType Directory -Force -Path $wakeDst | Out-Null
    Get-ChildItem -Path $wakeSrc -Filter "*.onnx" | ForEach-Object {
        Copy-Item $_.FullName "$wakeDst\" -Force
    }
    Write-Host "[OK] Installed bundled 'Hey Rosie' ONNX wake-word models to $wakeDst" -ForegroundColor Green
}
$uninSrc = Join-Path $BundleDir "uninstall.ps1"
if (-not (Test-Path $uninSrc)) { $uninSrc = Join-Path $PSScriptRoot "uninstall-windows.ps1" }
if (Test-Path $uninSrc) {
    Copy-Item $uninSrc "$InstallDir\uninstall.ps1" -Force
}
Write-Host "[OK] Installed rosie.exe + Vulkan & ONNX runtime DLLs to $InstallDir" -ForegroundColor Green

# 2. Download verified Gemma 4 Q4_K_M GGUF + Q8_0 Audio mmproj + 94 MB MTP Speculative Assistant
if ($Model -eq "e2b") {
    $modelTag  = "gemma4:e2b"
    $ggufUrl   = "https://huggingface.co/unsloth/gemma-4-E2B-it-GGUF/resolve/main/gemma-4-E2B-it-Q4_K_M.gguf"
    $mmprojUrl = "https://huggingface.co/ggml-org/gemma-4-E2B-it-GGUF/resolve/main/mmproj-gemma-4-E2B-it-Q8_0.gguf"
    $mtpUrl    = "https://huggingface.co/ggml-org/gemma-4-E2B-it-GGUF/resolve/main/mtp-gemma-4-E2B-it-Q8_0.gguf"
    $ggufOut   = Join-Path $ModelsDir "gemma4-e2b.gguf"
    $mmprojOut = Join-Path $ModelsDir "mmproj-gemma4-e2b.gguf"
    $mtpOut    = Join-Path $ModelsDir "mtp-gemma4-e2b.gguf"
} else {
    $modelTag  = "gemma4:e4b"
    $ggufUrl   = "https://huggingface.co/unsloth/gemma-4-E4B-it-GGUF/resolve/main/gemma-4-E4B-it-Q4_K_M.gguf"
    $mmprojUrl = "https://huggingface.co/ggml-org/gemma-4-E4B-it-GGUF/resolve/main/mmproj-gemma-4-E4B-it-Q8_0.gguf"
    $mtpUrl    = "https://huggingface.co/ggml-org/gemma-4-E4B-it-GGUF/resolve/main/mtp-gemma-4-E4B-it-Q8_0.gguf"
    $ggufOut   = Join-Path $ModelsDir "gemma4-e4b.gguf"
    $mmprojOut = Join-Path $ModelsDir "mmproj-gemma4-e4b.gguf"
    $mtpOut    = Join-Path $ModelsDir "mtp-gemma4-e4b.gguf"
}

function Download-WithResume([string]$Url, [string]$Dest, [string]$Label, [long]$MinBytes = 100MB) {
    if ((Test-Path $Dest) -and ((Get-Item $Dest).Length -gt $MinBytes)) {
        Write-Host "[OK] $Label already exists: $Dest" -ForegroundColor Green
        return
    }
    Write-Host "Downloading $Label..." -ForegroundColor Yellow
    if (Get-Command curl.exe -ErrorAction SilentlyContinue) {
        & curl.exe -L -C - --progress-bar -o $Dest $Url
        if ($LASTEXITCODE -ne 0) { throw "curl.exe failed downloading $Label" }
    } else {
        Invoke-WebRequest -Uri $Url -OutFile $Dest
    }
    Write-Host "[OK] Saved $Label" -ForegroundColor Green
}

Download-WithResume $ggufUrl   $ggufOut   "Gemma 4 ($Model Q4_K_M) GGUF" 1000MB
Download-WithResume $mmprojUrl $mmprojOut "Gemma 4 ($Model) Audio mmproj" 100MB
Download-WithResume $mtpUrl    $mtpOut    "Gemma 4 ($Model) 94 MB MTP Speculative Draft" 40MB

# 3. Write starter config.toml if missing (with chosen model + 3-layer Game Mode enabled!)
if (-not (Test-Path $ConfigPath)) {
@"
# Rosie for Windows configuration (%APPDATA%\rosie\config.toml)

[hud]
position = "bottom-center"
palette = "gemini"
glow_intensity = 1.0

[llm]
model = "$modelTag"
cleanup_mode = "faithful"
idle_unload_secs = 300
app_aware = true
vocabulary = ["Rosie", "C17", "Vulkan"]

[asr]
idle_unload_secs = 300
restore_clipboard = true

[audio]
# Leave empty for Windows default mic, or switch anytime from the System Tray -> Microphone menu
device = ""
noise_gate_db = -32.0

[preview]
enabled = true
interval_ms = 450

[language]
primary = "en"
secondary = "tr"

[wake]
enabled = true
model = "hey_rosie"
threshold = 0.50
auto_stop = true
auto_stop_silence_ms = 2200

[game_mode]
# Automatically unloads model to 0 MB VRAM for fullscreen, windowed, or high-VRAM games
enabled = true
vram_pressure_pct = 75
processes = []

[commands]
enabled = true
trailing_send = true
"@ | Set-Content -Path $ConfigPath -Encoding UTF8
    Write-Host "[OK] Created $ConfigPath" -ForegroundColor Green
}

# 4. Create Start Menu shortcut (+ optional Startup shortcut)
$wsh = New-Object -ComObject WScript.Shell
$startMenu = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Rosie.lnk"
$sc = $wsh.CreateShortcut($startMenu)
$sc.TargetPath = "$InstallDir\rosie.exe"
$sc.WorkingDirectory = $InstallDir
$sc.Description = "Rosie — Local Voice Dictation"
$sc.Save()

if ($AutoStart) {
    $startup = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Startup\Rosie.lnk"
    Copy-Item $startMenu $startup -Force
    Write-Host "[OK] Enabled automatic launch on Windows login" -ForegroundColor Green
}

Write-Host "`nRosie installed! Launch from Start Menu or run: $InstallDir\rosie.exe" -ForegroundColor Cyan
Write-Host "Shortcuts: RCtrl+RAlt (Record) | Enter (Submit) | Esc (Cancel) | RCtrl+RAlt+RShift (EN/TR) | Ctrl+Alt+H (History) | Ctrl+Alt+, (Quick Settings)"
Write-Host "Tip: Right-click the Rosie tray icon to pick your microphone, open Quick Settings, or toggle Game Mode."
Write-Host "Uninstall anytime: powershell -ExecutionPolicy Bypass -File `"$InstallDir\uninstall.ps1`"`n"
