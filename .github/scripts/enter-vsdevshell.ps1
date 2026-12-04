# Loads the MSVC x64 environment (the VS developer shell) into the current
# PowerShell session. Run it with dot-source: . .github/scripts/enter-vsdevshell.ps1
# It finds Visual Studio with vswhere, which ships with Visual Studio.
# It also leaves VCPKG_ROOT pointing at the vcpkg bundled with Visual Studio.

# Dot-sourced: put $ErrorActionPreference back at the end, so it does not turn
# the stderr output of native commands (cmake warnings) into errors afterwards.
$previousErrorActionPreference = $ErrorActionPreference
$ErrorActionPreference = 'Stop'
try {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw "vswhere.exe not found at '$vswhere'. Is Visual Studio installed?"
    }

    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw 'No Visual Studio with the MSVC x64 tools (Microsoft.VisualStudio.Component.VC.Tools.x86.x64) was found.'
    }
    $vsPath = @($vsPath)[0]
    Write-Host "Visual Studio: $vsPath"

    $devShellDll = Join-Path $vsPath 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll'
    if (-not (Test-Path -LiteralPath $devShellDll)) {
        throw "Microsoft.VisualStudio.DevShell.dll not found at '$devShellDll'."
    }
    Import-Module $devShellDll
    Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'

    if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
        throw 'cl.exe is not in PATH after Enter-VsDevShell.'
    }

    if (-not $env:VCPKG_ROOT -or -not (Test-Path -LiteralPath (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))) {
        throw "VCPKG_ROOT ('$env:VCPKG_ROOT') has no scripts\buildsystems\vcpkg.cmake. Is the Visual Studio component Microsoft.VisualStudio.Component.Vcpkg installed?"
    }
    Write-Host "vcpkg: $env:VCPKG_ROOT"
}
finally {
    $ErrorActionPreference = $previousErrorActionPreference
}
