# Installs the Qt 6.12.1 msvc2022_64 modules this project needs (qtbase, qtsvg,
# qthttpserver and qtwebsockets) from download.qt.io into <Root>\6.12.1\msvc2022_64.
# Every archive is checked against a SHA-256 pinned here before it is extracted.
param(
    [Parameter(Mandatory = $true)]
    [string]$Root
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$ProgressPreference = 'SilentlyContinue'

$baseUrl = 'https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64/'
$archives = @(
    @{ Dir = 'qt.qt6.6121.win64_msvc2022_64/';
       Name = '6.12.1-0-202611180427qtbase-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z';
       Sha256 = '7e96dac9569f350c4e328be9f4a53ed18175ebfeec3e997cdd16832582ceb71e' },
    @{ Dir = 'qt.qt6.6121.win64_msvc2022_64/';
       Name = '6.12.1-0-202611180427qtsvg-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z';
       Sha256 = 'a45551f4e5876ad1b2cd8d969967f78f5040f3c31cf9991892a3da130b8ee739' },
    @{ Dir = 'qt.qt6.6121.addons.qthttpserver.win64_msvc2022_64/';
       Name = '6.12.1-0-202611180427qthttpserver-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z';
       Sha256 = '090420d61a4d3cf6fb935372e85c52accb58ce98e02549c1f5dc4a49bb107078' },
    @{ Dir = 'qt.qt6.6121.addons.qtwebsockets.win64_msvc2022_64/';
       Name = '6.12.1-0-202611180427qtwebsockets-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z';
       Sha256 = 'aaac3376a4d010325be4ad3a7462cdf462dc9c650ce3ab4e5aa61fe829091fb0' }
)

$target = Join-Path $Root '6.12.1\msvc2022_64'
if (Test-Path -LiteralPath $target) {
    throw "'$target' already exists; refusing to overwrite it."
}

$sevenZip = Get-Command 7z -ErrorAction SilentlyContinue
if (-not $sevenZip) {
    throw '7z was not found in PATH.'
}

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('qt-download-' + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null

try {
    foreach ($a in $archives) {
        $file = Join-Path $tmp $a.Name
        Write-Host "Downloading $($a.Name)"
        Invoke-WebRequest -Uri ($baseUrl + $a.Dir + $a.Name) -OutFile $file -MaximumRetryCount 3 -RetryIntervalSec 10

        $actual = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -ne $a.Sha256) {
            throw "SHA-256 mismatch for $($a.Name): expected $($a.Sha256), got $actual."
        }
        Write-Host "SHA-256 OK: $($a.Name)"
    }

    # Nothing is extracted before all the archives have been verified.
    New-Item -ItemType Directory -Path $target -Force | Out-Null
    foreach ($a in $archives) {
        $file = Join-Path $tmp $a.Name
        Write-Host "Extracting $($a.Name)"
        & $sevenZip.Source x -y "-o$target" $file | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "7z failed with exit code $LASTEXITCODE on $($a.Name)."
        }
    }

    # Same bin\qt.conf as the local install: the prefix is the parent of bin.
    $qtConf = Join-Path $target 'bin\qt.conf'
    [System.IO.File]::WriteAllText($qtConf, "[Paths]`nPrefix=..`n", [System.Text.Encoding]::ASCII)

    foreach ($rel in @('lib\cmake\Qt6\Qt6Config.cmake', 'lib\cmake\Qt6HttpServer\Qt6HttpServerConfig.cmake', 'bin\Qt6Core.dll', 'plugins\platforms\qoffscreen.dll')) {
        if (-not (Test-Path -LiteralPath (Join-Path $target $rel))) {
            throw "Expected file missing after extraction: $rel"
        }
    }
    Write-Host "Qt 6.12.1 installed in $target"
}
finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
