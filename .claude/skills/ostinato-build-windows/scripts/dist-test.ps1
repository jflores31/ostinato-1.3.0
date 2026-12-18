# Tests the installed distribution from a copy outside the source tree, in a
# folder with a space in its name (quoting of the launchers), with only the
# Windows folders in PATH (no Qt or Visual Studio DLLs from elsewhere):
#  1. Drone.exe -v: the console launcher runs bin\drone.exe, the output goes
#     through the launcher's redirection, the exit code comes back
#  2. Ostinato.exe "<missing session with spaces>": the GUI launcher starts
#     bin\ostinato.exe with the argument intact (File not found dialog), and
#     ostinato starts bin\drone.exe, which listens on 7878 (not with -SkipGui)
#  3. bin\tls\qschannelbackend.dll is in the distribution (TLS of the RPC)
#  4. bin\drone.exe with Tls=required and tests\tls\test-rsa.p12 (test only)
#     prints the fingerprint of the certificate, listens, and a TLS client of
#     .NET (schannel) gets TLS 1.2 or later and that certificate on the loopback
#  5. drone.ini with a TlsCertificate that does not exist: drone exits with 1
#     and says why
# Leaves dist-test.png in -Work; stops only the processes it started.
# -SkipGui leaves out step 2 (it starts the GUI).
param(
    [string]$Dist = (Join-Path (Resolve-Path "$PSScriptRoot\..\..\..\..") 'out\ostinato-windows'),
    [string]$Work = (Join-Path $env:TEMP 'ostinato-dist-test'),
    [switch]$SkipGui
)
$ErrorActionPreference = 'Stop'
$T = Join-Path $Work 'dist test'
if (Test-Path $T) { Remove-Item $T -Recurse -Force }
New-Item -ItemType Directory $T -Force | Out-Null
Copy-Item $Dist "$T\ostinato-windows" -Recurse
$D = "$T\ostinato-windows"
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class DistWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    public static List<object[]> Windows(uint pid) {
        var list = new List<object[]>();
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid && IsWindowVisible(h)) {
                var title = new StringBuilder(256); GetWindowText(h, title, 256);
                RECT r; GetWindowRect(h, out r);
                list.Add(new object[] { title.ToString(), r, h });
            }
            return true;
        }, IntPtr.Zero);
        return list;
    }
}
"@
[void][DistWin]::SetProcessDPIAware()

"1. Drone.exe -v"
$out = & "$D\Drone.exe" -v 2>&1
"   exit=$LASTEXITCODE output: $($out -join ' / ')"

"2. Ostinato.exe with a missing session file"
if ($SkipGui) { "   skipped (-SkipGui)" }
else {
Set-Content "$D\bin\ostinato.ini" "[General]`r`nTheme=fluent-dark" -Encoding ASCII
$before = @(Get-Process ostinato, drone -ErrorAction SilentlyContinue | ForEach-Object Id)
$launcher = Start-Process "$D\Ostinato.exe" -ArgumentList '"D:\no existe\sesion con espacios.ossn"' -PassThru
try {
    [void]$launcher.WaitForExit(10000)
    "   launcher exit=$($launcher.ExitCode)"
    Start-Sleep -Seconds 9
    $new = @(Get-Process ostinato, drone -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id })
    $new | ForEach-Object { "   {0} pid {1}: {2}" -f $_.ProcessName, $_.Id, $_.Path }
    $listen = Get-NetTCPConnection -LocalPort 7878 -State Listen -ErrorAction SilentlyContinue |
        Where-Object { ($new | ForEach-Object Id) -contains $_.OwningProcess }
    "   7878 listening by a new drone: $([bool]$listen)"
    $app = $new | Where-Object ProcessName -eq 'ostinato' | Select-Object -First 1
    if ($app) {
        $wins = [DistWin]::Windows([uint32]$app.Id)
        $l = [int]::MaxValue; $t = [int]::MaxValue; $r = [int]::MinValue; $b = [int]::MinValue
        foreach ($w in $wins) {
            $rc = $w[1]
            "   window '$($w[0])' $($rc.Right - $rc.Left)x$($rc.Bottom - $rc.Top)"
            $l = [Math]::Min($l, $rc.Left); $t = [Math]::Min($t, $rc.Top)
            $r = [Math]::Max($r, $rc.Right); $b = [Math]::Max($b, $rc.Bottom)
        }
        if ($wins.Count) {
            [void][DistWin]::SetForegroundWindow($wins[0][2])
            Start-Sleep -Milliseconds 700
            $bmp = New-Object System.Drawing.Bitmap ($r - $l), ($b - $t)
            $g = [System.Drawing.Graphics]::FromImage($bmp)
            $g.CopyFromScreen($l, $t, 0, 0, $bmp.Size)
            $bmp.Save((Join-Path $Work 'dist-test.png'), [System.Drawing.Imaging.ImageFormat]::Png)
            $g.Dispose(); $bmp.Dispose()
            "   saved $(Join-Path $Work 'dist-test.png')"
        }
    }
}
finally {
    Get-Process ostinato, drone -ErrorAction SilentlyContinue |
        Where-Object { $before -notcontains $_.Id } | Stop-Process -Force
}
}

"3. TLS backend of Qt in the distribution"
$backend = Test-Path "$D\bin\tls\qschannelbackend.dll"
"   bin\tls\qschannelbackend.dll present: $backend"
if (-not $backend) { throw "bin\tls\qschannelbackend.dll is not in the distribution" }

# drone with a drone.ini next to it (portable mode), on a port of its own, on
# the loopback. The certificate is the one of tests\tls: its private key is
# public, for tests only.
$testCert = Join-Path (Resolve-Path "$PSScriptRoot\..\..\..\..") 'tests\tls\test-rsa.p12'
$testFingerprint = 'B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:F1:3D:89:00:CF:C3:7E:3F:14:AA:93:84:6A:65:95:72:27:CD'   # tests\tls\README.md
Copy-Item $testCert "$D\bin\drone-test.p12"
$tlsPort = 17878
$errFile = Join-Path $T 'drone-tls.err'

function Start-TlsDrone([string]$certificate) {
    Set-Content "$D\bin\drone.ini" "[RpcServer]`r`nAddress=127.0.0.1`r`nTls=required`r`nTlsCertificate=$certificate" -Encoding ASCII
    Remove-Item $errFile -ErrorAction SilentlyContinue
    $proc = Start-Process "$D\bin\drone.exe" -ArgumentList '-p', $tlsPort -PassThru -WindowStyle Hidden `
        -RedirectStandardError $errFile -RedirectStandardOutput (Join-Path $T 'drone-tls.out')
    $null = $proc.Handle    # without it ExitCode is empty after WaitForExit
    $proc
}

"4. drone with Tls=required and the test certificate"
$p = Start-TlsDrone 'drone-test.p12'
try {
    $deadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $deadline -and -not $p.HasExited -and
           -not ((Test-Path $errFile) -and (Select-String -Path $errFile -Pattern 'Ready to send traffic' -Quiet))) {
        Start-Sleep -Milliseconds 300
    }
    $err = if (Test-Path $errFile) { Get-Content $errFile } else { @() }
    $line = $err | Where-Object { $_ -like 'TLS required: certificate SHA-256 fingerprint *' } | Select-Object -First 1
    "   $line"
    $ready = [bool]($err | Where-Object { $_ -like 'Ready to send traffic*' })
    "   ready: $ready, exited: $($p.HasExited)"
    if (-not $line -or -not $ready) { throw "drone did not print its fingerprint and listen: $($err -join ' / ')" }
    if ($line -notlike "*$testFingerprint") {
        throw "unexpected fingerprint: $line"
    }

    # A TLS client of .NET (schannel): the handshake works and the certificate
    # is the one of the file. Nothing else is sent.
    $client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', $tlsPort)
    $script:presented = $null
    $callback = [System.Net.Security.RemoteCertificateValidationCallback]{
        param($sender, $cert, $chain, $errors)
        $sha = [System.Security.Cryptography.SHA256]::Create()
        $script:presented = ([BitConverter]::ToString($sha.ComputeHash($cert.GetRawCertData()))).Replace('-', '')
        return $true
    }
    $ssl = New-Object System.Net.Security.SslStream($client.GetStream(), $false, $callback)
    $ssl.AuthenticateAsClient('localhost')
    $protocol = "$($ssl.SslProtocol)"
    "   TLS client: protocol $protocol, fingerprint $($script:presented)"
    $ssl.Dispose(); $client.Close()
    if ($script:presented -ne $testFingerprint.Replace(':', '')) { throw 'the certificate of drone is not the one of the file' }
    if ($protocol -notmatch 'Tls12|Tls13') { throw "TLS 1.2 or later expected, got $protocol" }
    "   drone still running: $(-not $p.HasExited)"
}
finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
}

"5. drone with a TlsCertificate that does not exist"
$p = Start-TlsDrone 'no-such-file.p12'
if (-not $p.WaitForExit(30000)) { Stop-Process -Id $p.Id -Force; throw 'drone did not exit with a bad certificate' }
"   exit=$($p.ExitCode)"
$err = Get-Content $errFile
$bad = $err | Where-Object { $_ -like 'RpcServer/TlsCertificate *' } | Select-Object -First 1
"   $bad"
if ($p.ExitCode -ne 1 -or -not $bad) { throw "expected exit 1 and the reason, got $($p.ExitCode): $($err -join ' / ')" }
Remove-Item "$D\bin\drone.ini", "$D\bin\drone-test.p12" -ErrorAction SilentlyContinue
