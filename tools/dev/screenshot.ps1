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
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hh, bool repaint);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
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
Wait-Window $demo | Out-Null
$ctrlWnd = [IntPtr]::Zero; $targetWnd = [IntPtr]::Zero
for ($i = 0; $i -lt 50 -and ($ctrlWnd -eq [IntPtr]::Zero -or $targetWnd -eq [IntPtr]::Zero); $i++) {
    $ctrlWnd = [Win]::FindWindow("#32770", "mqm 데모 - 조작판")
    $targetWnd = [Win]::FindWindow("MqmDemoTarget", [NullString]::Value)
    Start-Sleep -Milliseconds 100
}
if ($targetWnd -eq [IntPtr]::Zero) { throw "데모의 대상 창을 찾지 못함" }

# 조작판을 왼쪽 위에, 대상 창을 그 아래에 둔다.
$r = New-Object Win+RECT
[Win]::GetWindowRect($ctrlWnd, [ref]$r) | Out-Null
$ctrlW = $r.R - $r.L; $ctrlH = $r.B - $r.T
[Win]::MoveWindow($ctrlWnd, 0, 0, $ctrlW, $ctrlH, $true) | Out-Null
[Win]::GetWindowRect($targetWnd, [ref]$r) | Out-Null
[Win]::MoveWindow($targetWnd, 0, $ctrlH, $r.R - $r.L, $r.B - $r.T, $true) | Out-Null

$pidOut = 0
$tid = [Win]::GetWindowThreadProcessId($targetWnd, [ref]$pidOut)
Write-Host "데모 pid $($demo.Id), 대상 스레드 $tid"

# 송신자 추적을 켠 상태로 시작한다 (mqm의 설정은 HKCU\Software\mqm\<실행 파일 이름>\Settings).
foreach ($name in "mqm", "mqm64") {
    New-Item -Path "HKCU:\Software\mqm\$name\Settings" -Force | Out-Null
    Set-ItemProperty -Path "HKCU:\Software\mqm\$name\Settings" -Name "PostTrace" -Value 1 -Type DWord
}
# 탭 번호: 0 문제 구간, 1 집계, 2 큐 내용, 3 로그, 4 송신자, 5 지연 지점. 그래프: 0 원인 띠, 1 큐 흐름, 2 스레드 시간표, 3 메시지별
$mqm = Start-Process -FilePath "$Bin\mqm64.exe" -ArgumentList "/attach", $demo.Id, $tid, "/tab", "0", "/graph", "0" -PassThru
$mqmWnd = Wait-Window $mqm
$screenW = [Win]::GetSystemMetrics(0); $screenH = [Win]::GetSystemMetrics(1)
if ($screenW - $ctrlW -ge 800) { [Win]::MoveWindow($mqmWnd, $ctrlW, 0, $screenW - $ctrlW, $screenH - 60, $true) | Out-Null }

Start-Sleep -Seconds 7
Save-Screen "1-flood-screen"
Save-Window $ctrlWnd "1-flood-demo"
Save-Window $targetWnd "1-flood-target"
Save-Window $mqmWnd "1-flood-mqm"
# 큐 내용 탭 (지금 큐에 무엇이 쌓여 있나)
$tab = [Win]::GetDlgItem($mqmWnd, 2003)
[Win]::SendMessage($tab, 0x1330, [IntPtr]2, [IntPtr]::Zero) | Out-Null   # TCM_SETCURFOCUS
Start-Sleep -Milliseconds 700
Save-Window $mqmWnd "1-flood-queue-mqm"
[Win]::SendMessage($tab, 0x1330, [IntPtr]0, [IntPtr]::Zero) | Out-Null

Start-Sleep -Seconds 6
Save-Screen "2-drain-screen"
Save-Window $ctrlWnd "2-drain-demo"
Save-Window $targetWnd "2-drain-target"
Save-Window $mqmWnd "2-drain-mqm"

# 그래프 보기 방식을 차례로 바꿔 본다 (보기 > 그래프 메뉴의 명령).
foreach ($g in @(@(32811, "flow"), @(32812, "timeline"), @(32813, "bymsg"))) {
    [Win]::PostMessage($mqmWnd, 0x0111, [IntPtr]$g[0], [IntPtr]::Zero) | Out-Null   # WM_COMMAND
    Start-Sleep -Milliseconds 800
    Save-Window $mqmWnd ("2-graph-" + $g[1] + "-mqm")
}
[Win]::PostMessage($mqmWnd, 0x0111, [IntPtr]32810, [IntPtr]::Zero) | Out-Null
Start-Sleep -Milliseconds 500

# 송신자 탭으로 바꾸고 첫 행을 더블클릭해 송신 위치(소스) 창을 띄운다.
$tab = [Win]::GetDlgItem($mqmWnd, 2003)
[Win]::SendMessage($tab, 0x1330, [IntPtr]4, [IntPtr]::Zero) | Out-Null   # TCM_SETCURFOCUS
Start-Sleep -Seconds 1
$list = [Win]::GetDlgItem($mqmWnd, 2006)
$pos = [IntPtr](60 + (36 -shl 16))
[Win]::PostMessage($list, 0x0203, [IntPtr]1, $pos) | Out-Null            # WM_LBUTTONDBLCLK
[Win]::PostMessage($list, 0x0202, [IntPtr]::Zero, $pos) | Out-Null       # WM_LBUTTONUP
Start-Sleep -Seconds 3
Save-Screen "3-source-screen"
$srcWnd = [Win]::FindWindow("MqmSourceWnd", [NullString]::Value)
if ($srcWnd -ne [IntPtr]::Zero) { Save-Window $srcWnd "3-source-window" } else { Write-Host "송신 위치 창을 찾지 못함" }
Save-Window $mqmWnd "3-source-mqm"

foreach ($p in $mqm, $demo) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }

# 두 번째: 느린 핸들러 시나리오. 지연 지점 탭과, 첫 행을 더블클릭해 뜨는 호출 스택 창을 캡처한다.
Start-Sleep -Seconds 1
$demo = Start-Process -FilePath "$Bin\mqmdemo64.exe" -ArgumentList "slow" -PassThru
Wait-Window $demo | Out-Null
$targetWnd = [IntPtr]::Zero
for ($i = 0; $i -lt 50 -and $targetWnd -eq [IntPtr]::Zero; $i++) {
    $targetWnd = [Win]::FindWindow("MqmDemoTarget", [NullString]::Value)
    Start-Sleep -Milliseconds 100
}
if ($targetWnd -eq [IntPtr]::Zero) { throw "데모의 대상 창을 찾지 못함 (slow)" }
$tid = [Win]::GetWindowThreadProcessId($targetWnd, [ref]$pidOut)
$mqm = Start-Process -FilePath "$Bin\mqm64.exe" -ArgumentList "/attach", $demo.Id, $tid, "/tab", "5", "/graph", "0" -PassThru
$mqmWnd = Wait-Window $mqm
if ($screenW - $ctrlW -ge 800) { [Win]::MoveWindow($mqmWnd, $ctrlW, 0, $screenW - $ctrlW, $screenH - 60, $true) | Out-Null }
Start-Sleep -Seconds 7
Save-Window $mqmWnd "4-hot-mqm"
$list = [Win]::GetDlgItem($mqmWnd, 2008)
[Win]::PostMessage($list, 0x0203, [IntPtr]1, $pos) | Out-Null            # WM_LBUTTONDBLCLK
[Win]::PostMessage($list, 0x0202, [IntPtr]::Zero, $pos) | Out-Null       # WM_LBUTTONUP
Start-Sleep -Seconds 3
Save-Screen "4-hot-screen"
$srcWnd = [Win]::FindWindow("MqmSourceWnd", [NullString]::Value)
if ($srcWnd -ne [IntPtr]::Zero) { Save-Window $srcWnd "4-hot-window" } else { Write-Host "호출 스택 창을 찾지 못함" }

# 메시지 로그 탭: 느린 처리 행에 [스택 N개]가 보이는지
$tab = [Win]::GetDlgItem($mqmWnd, 2003)
[Win]::SendMessage($tab, 0x1330, [IntPtr]3, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 2
Save-Window $mqmWnd "5-log-mqm"

# 문제 구간 탭 + 스레드 시간표. 첫 행을 더블클릭하면 그 구간에서 채집한 호출 스택 창이 뜬다.
if ($srcWnd -ne [IntPtr]::Zero) { [Win]::PostMessage($srcWnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }   # WM_CLOSE
[Win]::SendMessage($tab, 0x1330, [IntPtr]0, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 1
Save-Window $mqmWnd "6-slow-cause-mqm"
[Win]::PostMessage($mqmWnd, 0x0111, [IntPtr]32812, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 1
Save-Window $mqmWnd "6-slow-timeline-mqm"
$list = [Win]::GetDlgItem($mqmWnd, 2009)
[Win]::PostMessage($list, 0x0203, [IntPtr]1, $pos) | Out-Null            # WM_LBUTTONDBLCLK
[Win]::PostMessage($list, 0x0202, [IntPtr]::Zero, $pos) | Out-Null       # WM_LBUTTONUP
Start-Sleep -Seconds 3
Save-Screen "6-slow-incident-screen"
[Win]::PostMessage($mqmWnd, 0x0111, [IntPtr]32810, [IntPtr]::Zero) | Out-Null
Start-Sleep -Milliseconds 500

foreach ($p in $mqm, $demo) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }

# 세 번째: 멈춘 방식. 데모의 ③을 "뮤텍스 - 다른 스레드가 쥐고 있음"으로 실행한다.
# 문제 구간 탭의 '멈춘 방식' 열, 지연 지점 탭, 호출 스택 창(표본과 그때 막고 있던 스레드)을 캡처한다.
Start-Sleep -Seconds 1
$demo = Start-Process -FilePath "$Bin\mqmdemo64.exe" -ArgumentList "mutex" -PassThru
$ctrlWnd = Wait-Window $demo
$targetWnd = [IntPtr]::Zero
for ($i = 0; $i -lt 50 -and $targetWnd -eq [IntPtr]::Zero; $i++) {
    $targetWnd = [Win]::FindWindow("MqmDemoTarget", [NullString]::Value)
    Start-Sleep -Milliseconds 100
}
if ($targetWnd -eq [IntPtr]::Zero) { throw "데모의 대상 창을 찾지 못함 (mutex)" }
$tid = [Win]::GetWindowThreadProcessId($targetWnd, [ref]$pidOut)
$mqm = Start-Process -FilePath "$Bin\mqm64.exe" -ArgumentList "/attach", $demo.Id, $tid, "/tab", "0", "/graph", "0" -PassThru
$mqmWnd = Wait-Window $mqm
if ($screenW - $ctrlW -ge 800) { [Win]::MoveWindow($mqmWnd, $ctrlW, 0, $screenW - $ctrlW, $screenH - 60, $true) | Out-Null }
Start-Sleep -Seconds 7
Save-Window $ctrlWnd "7-wait-demo"
Save-Window $mqmWnd "7-wait-incident-mqm"
$tab = [Win]::GetDlgItem($mqmWnd, 2003)
[Win]::SendMessage($tab, 0x1330, [IntPtr]5, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 2
Save-Window $mqmWnd "7-wait-hot-mqm"
$list = [Win]::GetDlgItem($mqmWnd, 2008)
[Win]::PostMessage($list, 0x0203, [IntPtr]1, $pos) | Out-Null            # WM_LBUTTONDBLCLK
[Win]::PostMessage($list, 0x0202, [IntPtr]::Zero, $pos) | Out-Null       # WM_LBUTTONUP
Start-Sleep -Seconds 3
$srcWnd = [Win]::FindWindow("MqmSourceWnd", [NullString]::Value)
if ($srcWnd -ne [IntPtr]::Zero) {
    Save-Window $srcWnd "7-wait-stack-window"
    # '다음'을 누르면 같은 순간에 뮤텍스를 쥐고 있던 스레드의 호출 스택이 나온다.
    [Win]::SendMessage($srcWnd, 0x0111, [IntPtr]2106, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Seconds 2
    Save-Window $srcWnd "7-wait-owner-window"
} else { Write-Host "호출 스택 창을 찾지 못함 (mutex)" }

foreach ($p in $mqm, $demo) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
Get-ChildItem $Out | Select-Object Name, Length
