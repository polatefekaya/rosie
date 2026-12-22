# Clean Uninstaller for Volly on Windows 10/11
#
# Stops any running Volly instance and removes:
#   - Binaries & Vulkan/llama.cpp/mtmd DLLs (%LOCALAPPDATA%\Volly)
#   - Downloaded Gemma 4 GGUF & Audio mmproj models (%LOCALAPPDATA%\Volly\models)
#   - Persistent & session dictation history (history.jsonl in %LOCALAPPDATA%\Volly and %TEMP%)
#   - Configuration (%APPDATA%\volly\config.toml)
#   - Start Menu & Startup shortcuts
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File .\uninstall.ps1               # full wipe (prompts to confirm)
#   powershell -ExecutionPolicy Bypass -File .\uninstall.ps1 -Force        # full wipe without prompt
#   powershell -ExecutionPolicy Bypass -File .\uninstall.ps1 -KeepModels   # keep downloaded ~4-6.5 GB GGUF models
#   powershell -ExecutionPolicy Bypass -File .\uninstall.ps1 -KeepConfig   # keep %APPDATA%\volly\config.toml
param(
    [switch]$KeepModels,
    [switch]$KeepConfig,
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$InstallDir = Join-Path $env:LOCALAPPDATA "Volly"
$ModelsDir  = Join-Path $InstallDir "models"
$ConfigDir  = Join-Path $env:APPDATA "volly"
$StartLink  = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Volly.lnk"
$StartUnin  = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Uninstall Volly.lnk"
$AutoLink   = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Startup\Volly.lnk"
$TempHist   = Join-Path $env:TEMP "history.jsonl"

function Get-DirBytes([string]$Path) {
    if (-not (Test-Path $Path)) { return [int64]0 }
    $sum = (Get-ChildItem -Path $Path -Recurse -Force -File -ErrorAction SilentlyContinue |
            Measure-Object -Property Length -Sum).Sum
    if ($null -eq $sum) { return [int64]0 }
    return [int64]$sum
}

function Format-Size([int64]$Bytes) {
    if ($Bytes -ge 1GB) { return "{0:N2} GB" -f ($Bytes / 1GB) }
    if ($Bytes -ge 1MB) { return "{0:N1} MB" -f ($Bytes / 1MB) }
    if ($Bytes -ge 1KB) { return "{0:N0} KB" -f ($Bytes / 1KB) }
    return "$Bytes B"
}

Write-Host "`n============================================" -ForegroundColor Cyan
Write-Host "  Volly for Windows — Clean Uninstaller" -ForegroundColor Cyan
Write-Host "============================================`n" -ForegroundColor Cyan

$installBytes = Get-DirBytes $InstallDir
$modelsBytes  = Get-DirBytes $ModelsDir
$configBytes  = Get-DirBytes $ConfigDir
$reclaimBytes = $installBytes + $configBytes
if ($KeepModels) { $reclaimBytes -= $modelsBytes }
if ($KeepConfig) { $reclaimBytes -= $configBytes }
if ($reclaimBytes -lt 0) { $reclaimBytes = 0 }

Write-Host "Items to remove:"
Write-Host "  - App & Vulkan DLLs : $InstallDir"
if (-not $KeepModels) {
    Write-Host "  - Gemma 4 Models    : $ModelsDir ($(Format-Size $modelsBytes))"
} else {
    Write-Host "  - Gemma 4 Models    : KEPT (-KeepModels)" -ForegroundColor Yellow
}
if (-not $KeepConfig) {
    Write-Host "  - User Config       : $ConfigDir"
} else {
    Write-Host "  - User Config       : KEPT (-KeepConfig)" -ForegroundColor Yellow
}
Write-Host "  - Shortcuts & Temp  : Start Menu, Startup, %TEMP%\history.jsonl"
Write-Host "  - Estimated space   : ~$(Format-Size $reclaimBytes)`n"

if (-not $Force) {
    $ans = Read-Host "Proceed with complete Volly removal? [y/N]"
    if ($ans -notin @("y", "Y", "yes", "YES")) {
        Write-Host "Uninstall cancelled." -ForegroundColor Yellow
        exit 0
    }
}

# Leave install directory if the shell's current working directory is inside it
try {
    $cwd = (Get-Location).Path
    if ($cwd.StartsWith($InstallDir, [System.StringComparison]::OrdinalIgnoreCase)) {
        Set-Location $env:USERPROFILE
    }
} catch {}

# 1. Stop any running volly.exe processes so binaries & DLLs are unlocked
$procs = Get-Process -Name "volly" -ErrorAction SilentlyContinue
if ($procs) {
    Write-Host "Stopping running Volly process(es)..." -ForegroundColor Yellow
    $procs | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 450
    Write-Host "[OK] Stopped Volly" -ForegroundColor Green
}

# 2. Remove Start Menu & Startup shortcuts
foreach ($lnk in @($StartLink, $StartUnin, $AutoLink)) {
    if (Test-Path $lnk) {
        Remove-Item -Path $lnk -Force -ErrorAction SilentlyContinue
        Write-Host "[OK] Removed shortcut: $lnk" -ForegroundColor Green
    }
}

# 3. Remove %APPDATA%\volly config directory (unless -KeepConfig)
if (-not $KeepConfig -and (Test-Path $ConfigDir)) {
    Remove-Item -Path $ConfigDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host "[OK] Removed config: $ConfigDir" -ForegroundColor Green
}

# 4. Remove temporary runtime history & any leftover volly temp files
if (Test-Path $TempHist) {
    Remove-Item -Path $TempHist -Force -ErrorAction SilentlyContinue
    Write-Host "[OK] Removed temp history: $TempHist" -ForegroundColor Green
}
Get-ChildItem -Path $env:TEMP -Filter "volly*" -ErrorAction SilentlyContinue | ForEach-Object {
    Remove-Item -Path $_.FullName -Recurse -Force -ErrorAction SilentlyContinue
}

# 5. Remove %LOCALAPPDATA%\Volly (app, Vulkan/llama/mtmd DLLs, history, and models unless -KeepModels)
if (Test-Path $InstallDir) {
    if ($KeepModels) {
        Get-ChildItem -Path $InstallDir -Force -ErrorAction SilentlyContinue | Where-Object {
            $_.Name -ine "models"
        } | ForEach-Object {
            Remove-Item -Path $_.FullName -Recurse -Force -ErrorAction SilentlyContinue
        }
        Write-Host "[OK] Removed Volly app & DLLs (kept $ModelsDir)" -ForegroundColor Green
    } else {
        try {
            Remove-Item -Path $InstallDir -Recurse -Force -ErrorAction Stop
            Write-Host "[OK] Removed $InstallDir (app, DLLs, history & models)" -ForegroundColor Green
        } catch {
            # If PowerShell itself is executing this script from inside $InstallDir, finish deletion asynchronously
            Start-Process -FilePath "cmd.exe" -ArgumentList "/c ping 127.0.0.1 -n 2 >nul & rmdir /s /q `"$InstallDir`"" -WindowStyle Hidden
            Write-Host "[OK] Scheduled final cleanup of $InstallDir" -ForegroundColor Green
        }
    }
}

Write-Host "`nVolly has been completely removed from Windows (reclaimed ~$(Format-Size $reclaimBytes)).`n" -ForegroundColor Cyan
