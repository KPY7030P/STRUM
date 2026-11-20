# Run once. Creates STRUM subfolders for VST3 and CLAP and grants the current user write
# access to those two folders only, so tools/install.sh works without admin rights.
# Re-launches itself elevated (UAC prompt) when needed. ASCII only: PowerShell 5.1 reads
# BOM-less files as ANSI.
param([string]$ForUser = "$env:USERDOMAIN\$env:USERNAME")
$ErrorActionPreference = 'Stop'

# 64-bit Common Files even from a 32-bit PowerShell window
$common = if ($env:CommonProgramW6432) { $env:CommonProgramW6432 } else { $env:CommonProgramFiles }
$dirs = @("$common\VST3\STRUM", "$common\CLAP\STRUM")

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
           ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Start-Process powershell -Verb RunAs -Wait -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-ForUser', "`"$ForUser`"")
    $fail = $false
    foreach ($d in $dirs) {
        if (Test-Path $d) { Write-Host "ok: $d" } else { Write-Host "NOT CREATED: $d"; $fail = $true }
    }
    if ($fail) { exit 1 } else { exit 0 }
}

foreach ($d in $dirs) {
    New-Item -ItemType Directory -Force $d | Out-Null
    icacls $d /grant "${ForUser}:(OI)(CI)M" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "icacls failed for $d" }
    Write-Host "ok: $d -> $ForUser"
}
Start-Sleep -Seconds 2
