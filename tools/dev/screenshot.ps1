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

# mqm의 설정 (HKCU\Software\mqm\<실행 파일 이름>\Settings): 송신자 추적을 켜고,
# 데모가 시나리오를 시작·정지할 때마다 보내는 WM_APP+30을 구간 표시 메시지로 정한다.
foreach ($name in "mqm", "mqm64") {
    New-Item -Path "HKCU:\Software\mqm\$name\Settings" -Force | Out-Null
    Set-ItemProperty -Path "HKCU:\Software\mqm\$name\Settings" -Name "SenderTrace" -Value 1 -Type DWord
    Set-ItemProperty -Path "HKCU:\Software\mqm\$name\Settings" -Name "MarkMsg" -Value 0x801E -Type DWord
}

# 데모: 6초 뒤에 폭주를 10초 동안 실행한다 (5초쯤부터 큐 한도에 닿아 PostMessage가 실패한다).
# 그 사이에 mqm을 붙여 두므로 시작할 때의 구간 표시(1)와 멈출 때의 구간 표시(2)를 모두 본다.
$demo = Start-Process -FilePath "$Bin\mqmdemo64.exe" -ArgumentList "flood", "6" -PassThru
$started = Get-Date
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

# "/section 1": 구간 1(폭주하는 동안)이 끝나면 그 구간을 고른다. 탭 번호: 0 메시지, 1 송신자.
$mqm = Start-Process -FilePath "$Bin\mqm64.exe" -ArgumentList "/attach", $demo.Id, $tid, "/section", "1" -PassThru
$mqmWnd = Wait-Window $mqm
$screenW = [Win]::GetSystemMetrics(0); $screenH = [Win]::GetSystemMetrics(1)
if ($screenW - $ctrlW -ge 800) { [Win]::MoveWindow($mqmWnd, $ctrlW, 0, $screenW - $ctrlW, $screenH - 60, $true) | Out-Null }

function Wait-Until([double]$sec) {
    $left = $sec - ((Get-Date) - $started).TotalSeconds
    if ($left -gt 0) { Start-Sleep -Milliseconds ([int]($left * 1000)) }
}

# 1. 폭주 중 (시작 7초 뒤): 처음 뜨는 화면(메시지 탭) 그대로
Wait-Until 13
Save-Screen "1-flood-screen"
Save-Window $ctrlWnd "1-flood-demo"
Save-Window $targetWnd "1-flood-target"
Save-Window $mqmWnd "1-flood-mqm"

# 2. 폭주가 끝난 뒤: 구간 1이 골라져 그 구간만 집계한 화면
Wait-Until 19
Save-Screen "2-section-screen"
Save-Window $mqmWnd "2-section-mqm"

# 3. 송신자 탭 (구간 1에서 보낸 것만)으로 바꾸고 첫 행을 더블클릭해 호출 스택 창을 띄운다.
$tab = [Win]::GetDlgItem($mqmWnd, 2003)
[Win]::SendMessage($tab, 0x1330, [IntPtr]1, [IntPtr]::Zero) | Out-Null   # TCM_SETCURFOCUS
Start-Sleep -Seconds 1
Save-Window $mqmWnd "3-sender-mqm"
$list = [Win]::GetDlgItem($mqmWnd, 2006)
$pos = [IntPtr](60 + (36 -shl 16))
[Win]::PostMessage($list, 0x0203, [IntPtr]1, $pos) | Out-Null            # WM_LBUTTONDBLCLK
[Win]::PostMessage($list, 0x0202, [IntPtr]::Zero, $pos) | Out-Null       # WM_LBUTTONUP
Start-Sleep -Seconds 3
Save-Screen "3-source-screen"
$srcWnd = [Win]::FindWindow("MqmSourceWnd", [NullString]::Value)
if ($srcWnd -ne [IntPtr]::Zero) { Save-Window $srcWnd "3-source-window" } else { Write-Host "호출 스택 창을 찾지 못함" }

# 4. 구간 선택을 풀고 (보기 > 구간 선택 해제) 메시지 탭으로 돌아온 전체 화면
[Win]::SendMessage($mqmWnd, 0x0111, [IntPtr]32782, [IntPtr]::Zero) | Out-Null   # WM_COMMAND, ID_VIEW_ALLSECTIONS
[Win]::SendMessage($tab, 0x1330, [IntPtr]0, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 1
Save-Window $mqmWnd "4-all-mqm"

foreach ($p in $mqm, $demo) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
Get-ChildItem $Out | Select-Object Name, Length
