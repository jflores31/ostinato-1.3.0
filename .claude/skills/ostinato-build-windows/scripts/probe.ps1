# Starts ostinato.exe with its log redirected to a file, lists the visible
# top-level windows of the process (main window, message boxes, a splash
# screen still up), brings the topmost to the front, captures the area they
# cover to a PNG and stops only the processes it started.
#
#   probe.ps1 -Exe <ostinato.exe> -Out <png> -Log <log> [-AppArgs @('-d', ...)]
#
# Pass -d in AppArgs to get the log of a release build.
param(
    [Parameter(Mandatory)] [string]$Exe,
    [Parameter(Mandatory)] [string]$Out,
    [Parameter(Mandatory)] [string]$Log,
    [string[]]$AppArgs = @(),
    [int]$SettleSeconds = 8,
    [string]$QtBin = 'C:\Qt\6.12.1\msvc2022_64\bin'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class ProbeWin {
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
[void][ProbeWin]::SetProcessDPIAware()

if (Test-Path $QtBin) { $env:PATH = "$QtBin;$env:PATH" }
$env:QT_FORCE_STDERR_LOGGING = '1'
$before = @(Get-Process drone, ostinato -ErrorAction SilentlyContinue | ForEach-Object Id)
$startArgs = @{ FilePath = $Exe; PassThru = $true; RedirectStandardError = $Log
                RedirectStandardOutput = "$Log.out"; WorkingDirectory = (Split-Path $Exe) }
if ($AppArgs.Count) { $startArgs.ArgumentList = $AppArgs }
$p = Start-Process @startArgs
try {
    Start-Sleep -Seconds $SettleSeconds
    "exited=$($p.HasExited)"
    $wins = [ProbeWin]::Windows([uint32]$p.Id)
    $l = [int]::MaxValue; $t = [int]::MaxValue; $r = [int]::MinValue; $b = [int]::MinValue
    foreach ($w in $wins) {
        $rc = $w[1]
        "window '$($w[0])' at $($rc.Left),$($rc.Top) $($rc.Right - $rc.Left)x$($rc.Bottom - $rc.Top)"
        $l = [Math]::Min($l, $rc.Left); $t = [Math]::Min($t, $rc.Top)
        $r = [Math]::Max($r, $rc.Right); $b = [Math]::Max($b, $rc.Bottom)
    }
    if ($wins.Count) {
        [void][ProbeWin]::SetForegroundWindow($wins[0][2])   # topmost first
        Start-Sleep -Milliseconds 700
        $bmp = New-Object System.Drawing.Bitmap ($r - $l), ($b - $t)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($l, $t, 0, 0, $bmp.Size)
        $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        "saved $Out"
    }
}
finally {
    Get-Process drone, ostinato -ErrorAction SilentlyContinue |
        Where-Object { $before -notcontains $_.Id } | Stop-Process -Force
}
