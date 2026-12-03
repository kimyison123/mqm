# 데모에 mqm을 붙인 화면을 캡처한다 (CI에서 화면이 제대로 그려지는지 확인하는 용도).
#   tools\dev\screenshot.ps1 -Bin bin\Release -Out shots
param([string]$Bin = "bin\Release", [string]$Out = "shots")

$ErrorActionPreference = "Stop"
$Bin = (Resolve-Path $Bin).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Win {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hh, bool repaint);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
"@
[Win]::SetProcessDPIAware() | Out-Null

function Save-Screen([string]$name) {
    try {
        $w = [Win]::GetSystemMetrics(0); $h = [Win]::GetSystemMetrics(1)
        $bmp = New-Object System.Drawing.Bitmap $w, $h
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
        $g.Dispose()
        $bmp.Save("$Out\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
        $bmp.Dispose()
        Write-Host "저장: $name.png (${w}x${h})"
    } catch { Write-Host "화면 캡처 실패 ($name): $_" }
}

function Save-Window([IntPtr]$hwnd, [string]$name) {
    try {
        $r = New-Object Win+RECT
        [Win]::GetWindowRect($hwnd, [ref]$r) | Out-Null
        $w = $r.R - $r.L; $h = $r.B - $r.T
        if ($w -le 0 -or $h -le 0) { throw "창 크기를 알 수 없음" }
        $bmp = New-Object System.Drawing.Bitmap $w, $h
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $g.GetHdc()
        $ok = [Win]::PrintWindow($hwnd, $hdc, 2)
        $g.ReleaseHdc($hdc)
        $g.Dispose()
        if ($ok) { $bmp.Save("$Out\$name.png", [System.Drawing.Imaging.ImageFormat]::Png); Write-Host "저장: $name.png (${w}x${h})" }
        else { Write-Host "PrintWindow 실패 ($name)" }
        $bmp.Dispose()
    } catch { Write-Host "창 캡처 실패 ($name): $_" }
}

function Wait-Window($proc) {
    for ($i = 0; $i -lt 100; $i++) {
        $proc.Refresh()
        if ($proc.HasExited) { throw "$($proc.ProcessName) 프로세스가 끝남 (종료 코드 $($proc.ExitCode))" }
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { return $proc.MainWindowHandle }
        Start-Sleep -Milliseconds 100
    }
    throw "$($proc.ProcessName) 창이 나타나지 않음"
}

try { Set-DisplayResolution -Width 1920 -Height 1080 -Force | Out-Null } catch { Write-Host "해상도 변경 실패: $_" }
Write-Host ("화면 크기: {0}x{1}" -f [Win]::GetSystemMetrics(0), [Win]::GetSystemMetrics(1))

# 데모: 폭주를 10초 동안 실행 (5초쯤부터 큐 한도에 닿아 PostMessage가 실패한다)
$demo = Start-Process -FilePath "$Bin\mqmdemo64.exe" -ArgumentList "flood" -PassThru
$demoWnd = Wait-Window $demo
$r = New-Object Win+RECT
[Win]::GetWindowRect($demoWnd, [ref]$r) | Out-Null
$demoW = $r.R - $r.L; $demoH = $r.B - $r.T
[Win]::MoveWindow($demoWnd, 0, 0, $demoW, $demoH, $true) | Out-Null
$pidOut = 0
$tid = [Win]::GetWindowThreadProcessId($demoWnd, [ref]$pidOut)
Write-Host "데모 pid $($demo.Id), tid $tid"

$mqm = Start-Process -FilePath "$Bin\mqm64.exe" -ArgumentList "/attach", $demo.Id, $tid -PassThru
$mqmWnd = Wait-Window $mqm
$screenW = [Win]::GetSystemMetrics(0); $screenH = [Win]::GetSystemMetrics(1)
if ($screenW - $demoW -ge 900) { [Win]::MoveWindow($mqmWnd, $demoW, 0, $screenW - $demoW, $screenH - 60, $true) | Out-Null }

Start-Sleep -Seconds 7
Save-Screen "1-flood-screen"
Save-Window $demoWnd "1-flood-demo"
Save-Window $mqmWnd "1-flood-mqm"

Start-Sleep -Seconds 6
Save-Screen "2-drain-screen"
Save-Window $demoWnd "2-drain-demo"
Save-Window $mqmWnd "2-drain-mqm"

foreach ($p in $mqm, $demo) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
Get-ChildItem $Out | Select-Object Name, Length
