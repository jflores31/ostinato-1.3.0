# Enters the VS Build Tools 2026 x64 developer environment in the current
# PowerShell session (dot-source it: . .\devshell.ps1) and sets VCPKG_ROOT.
# Prints '"vswhere.exe" no se reconoce...' - harmless.
$ErrorActionPreference = 'Stop'
$vsRoot = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools'
& (Join-Path $vsRoot 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
if (-not $env:VCPKG_ROOT) { $env:VCPKG_ROOT = Join-Path $vsRoot 'VC\vcpkg' }
$ErrorActionPreference = 'Continue'
