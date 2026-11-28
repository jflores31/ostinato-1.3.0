# Tests the installed distribution from a copy outside the source tree, in a
# folder with a space in its name (quoting of the launchers), with only the
# Windows folders in PATH (no Qt or Visual Studio DLLs from elsewhere):
#  1. Drone.exe -v: the console launcher runs bin\drone.exe, the output goes
#     through the launcher's redirection, the exit code comes back
#  2. Ostinato.exe "<missing session with spaces>": the GUI launcher starts
#     bin\ostinato.exe with the argument intact (File not found dialog), and
#     ostinato starts bin\drone.exe, which listens on 7878
# Leaves dist-test.png in -Work; stops only the processes it started.
param(
    [string]$Dist = (Join-Path (Resolve-Path "$PSScriptRoot\..\..\..\..") 'out\ostinato-windows'),
    [string]$Work = (Join-Path $env:TEMP 'ostinato-dist-test')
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
