# 빌드 결과가 실제로 붙어서 측정하는지 확인한다 (32비트, 64비트 각각).
#   tools\dev\smoke.ps1 -Bin bin\Release
param([string]$Bin = "bin\Release")

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Bin = (Resolve-Path $Bin).Path
$failed = $false

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class SmokeWin {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
}
"@

# 대상, 시나리오, 요약 줄에서 0보다 커야 하는 값 (정규식의 첫 번째 묶음)
$sample = '스택 채집: 표본 ([\d,]+)개'
$cases = @(
    # 기본 설정: 부담 큰 훅(Sent, GETMESSAGE) 없이 측정한다. 300ms짜리 핸들러가 있으므로 스택이 채집되어야 한다.
    @{ exe = "testtarget"; scenario = "mix";      extra = @();             checks = @('Posted ([\d,]+),', $sample) },
    @{ exe = "testtarget"; scenario = "slow";     extra = @("--sysloops"); checks = @('Posted ([\d,]+),', $sample) },
    @{ exe = "testtarget"; scenario = "sent";     extra = @("--sent");     checks = @('Sent ([\d,]+),') },
    # Sent 훅 없이도 다른 스레드가 보낸 메시지 처리(200ms)가 "펌프 안 지연"으로 잡히고 스택이 채집되어야 한다.
    @{ exe = "testtarget"; scenario = "sentslow"; extra = @();             checks = @('펌프 호출 안에서 지연\)\s+([\d,]+)', $sample) },
    @{ exe = "testtarget"; scenario = "idle";     extra = @();             checks = @('펌프 밖 ([\d,]+),', $sample) },
    @{ exe = "testtarget"; scenario = "overflow"; extra = @();             checks = @('Posted ([\d,]+),', '한도 초과 ([\d,]+)건\)') },
    @{ exe = "mqmdemo";    scenario = "mix";      extra = @("--sent");     checks = @('Posted ([\d,]+),', 'Sent ([\d,]+),', 'Post 호출 ([\d,]+),') },
    @{ exe = "mqmdemo";    scenario = "slow";     extra = @();             checks = @('Posted ([\d,]+),', $sample) },
    # UI 스레드가 처리기 안에서 다시 post한다. 호출 스택이 깊어서 스택 기록을 확인하기 좋다.
    @{ exe = "mqmdemo";    scenario = "self";     extra = @();             checks = @('Posted ([\d,]+),', 'Post 호출 ([\d,]+),') }
)

foreach ($bits in 64, 32) {
    foreach ($case in $cases) {
        $exe = "$Bin\$($case.exe)$bits.exe"
        if (-not (Test-Path $exe)) { Write-Host "건너뜀: $exe 없음"; continue }
        Write-Host "===== ${bits}비트 / $($case.exe) $($case.scenario) ====="
        $argList = @($case.scenario)
        if ($case.exe -eq "testtarget") { $argList += "40" }
        $target = Start-Process -FilePath $exe -ArgumentList $argList -PassThru
        Start-Sleep -Seconds 2
        $attachArgs = @("attach", $target.Id)
        if ($case.exe -eq "mqmdemo") {
            # 데모는 창이 둘이다. 메시지를 받는 "대상 창"의 스레드에 붙어야 한다.
            # 창이 뜨는 데 걸리는 시간은 일정하지 않으므로 나타날 때까지 기다린다.
            $procId = 0
            $tid = 0
            for ($i = 0; $i -lt 100 -and $tid -eq 0; $i++) {
                $wnd = [SmokeWin]::FindWindow("MqmDemoTarget", [NullString]::Value)
                if ($wnd -ne [IntPtr]::Zero) { $tid = [SmokeWin]::GetWindowThreadProcessId($wnd, [ref]$procId) }
                if ($tid -eq 0) { Start-Sleep -Milliseconds 100 }
            }
            Write-Host "대상 창 스레드: $tid (데모 실행 중: $(-not $target.HasExited))"
            $attachArgs += $tid
        }
        $attachArgs += $case.extra
        $out = & "$Bin\mqmcli$bits.exe" @attachArgs --sec 5 --post --nocapture 2>&1 | Out-String
        $code = $LASTEXITCODE
        Write-Host $out
        if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
        if ($code -ne 0) {
            Write-Host "실패: mqmcli 종료 코드 $code"
            $failed = $true
            continue
        }
        foreach ($pattern in $case.checks) {
            $m = [regex]::Match($out, $pattern)
            $value = if ($m.Success) { [int64]($m.Groups[1].Value -replace ',', '') } else { -1 }
            if ($value -le 0) {
                Write-Host "실패: '$pattern' 값이 0보다 커야 하는데 $value"
                $failed = $true
            }
        }
    }
}

# 밀린 구간의 원인 판정. testtarget phases는 폭주, 느린 처리, Sent 끼어들기, 펌프 밖 작업을 차례로 일으킨다.
foreach ($bits in 64, 32) {
    $exe = "$Bin\testtarget$bits.exe"
    if (-not (Test-Path $exe)) { continue }
    Write-Host "===== ${bits}비트 / 밀린 구간의 원인 판정 ====="
    $target = Start-Process -FilePath $exe -ArgumentList "phases", "45" -PassThru
    Start-Sleep -Seconds 2
    $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 36 --nocapture 2>&1 | Out-String
    $code = $LASTEXITCODE
    if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
    $m = [regex]::Match($out, '(?s)== 밀린 구간.*?(?=\r?\n\r?\n|\z)')
    Write-Host $(if ($m.Success) { $m.Value } else { $out })
    if ($code -ne 0) { Write-Host "실패: mqmcli 종료 코드 $code"; $failed = $true; continue }
    foreach ($cause in "폭주", "느린 처리", "Sent 끼어들기", "펌프 밖 작업") {
        if (-not $out.Contains("[$cause]")) { Write-Host "실패: [$cause] 구간을 찾지 못함"; $failed = $true }
    }
}

# 멈춘 방식 판정. testtarget block은 UI 스레드를 임계 영역, 뮤텍스, 다른 스레드로 SendMessage, 이벤트, Sleep,
# CPU 계산으로 4초씩 차례로 붙잡는다. CPU를 썼는지 기다렸는지, 기다렸다면 무엇을 누가 쥐고 있었는지 나와야 한다.
foreach ($bits in 64, 32) {
    $exe = "$Bin\testtarget$bits.exe"
    if (-not (Test-Path $exe)) { continue }
    Write-Host "===== ${bits}비트 / 멈춘 방식 (CPU 사용 / 대기, 기다린 대상) ====="
    $target = Start-Process -FilePath $exe -ArgumentList "block", "40" -PassThru
    Start-Sleep -Seconds 2
    $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 27 --nocapture 2>&1 | Out-String
    $code = $LASTEXITCODE
    if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
    $m = [regex]::Match($out, '(?s)== 밀린 구간.*\z')
    Write-Host $(if ($m.Success) { $m.Value } else { $out })
    if ($code -ne 0) { Write-Host "실패: mqmcli 종료 코드 $code"; $failed = $true; continue }
    $checks = [ordered]@{
        "CPU를 쓰며 멈춘 곳"                 = 'CPU 사용 중 \(\d+%\)'
        "기다리며 멈춘 곳"                   = '대기 중 \(CPU \d+%\)'
        "Sleep"                              = '대기 중 \(CPU \d+%\) · Sleep'
        "뮤텍스와 그것을 쥔 스레드"          = '뮤텍스 → 스레드 \d+'
        "SendMessage와 받는 스레드"          = 'SendMessage 응답 → 스레드 \d+'
        "임계 영역과 그것을 쥔 스레드"       = '임계 영역 → 스레드 \d+'
        "막고 있던 스레드가 하던 일 (임계 영역)" = 'WorkerHoldsCriticalSection'
        "막고 있던 스레드의 호출 스택"       = '막고 있던 스레드 \d+'
        "막고 있던 스레드가 하던 일 (뮤텍스)" = 'WorkerHoldsMutex'
    }
    foreach ($name in $checks.Keys) {
        if ($out -notmatch $checks[$name]) { Write-Host "실패: $name - 출력에 없음 ($($checks[$name]))"; $failed = $true }
    }
}

# 영영 끝나지 않는 처리. testtarget deadlock은 3초 뒤 UI 스레드와 워커가 임계 영역 둘을 엇갈려 쥔다.
# 처리가 끝나지 않아 대상이 레코드를 보내지 못해도 문제 구간으로 잡혀야 한다.
foreach ($bits in 64, 32) {
    $exe = "$Bin\testtarget$bits.exe"
    if (-not (Test-Path $exe)) { continue }
    Write-Host "===== ${bits}비트 / 끝나지 않는 처리 (교착) ====="
    $target = Start-Process -FilePath $exe -ArgumentList "deadlock", "30" -PassThru
    Start-Sleep -Seconds 2
    $file = Join-Path $env:TEMP "mqm_deadlock_$bits.mqmlog"
    $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 9 --nocapture --save $file 2>&1 | Out-String
    $code = $LASTEXITCODE
    if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
    $m = [regex]::Match($out, '(?s)== 밀린 구간.*\z')
    Write-Host $(if ($m.Success) { $m.Value } else { $out })
    if ($code -ne 0) { Write-Host "실패: mqmcli 종료 코드 $code"; $failed = $true; continue }
    if (-not $out.Contains("끝나지 않음")) { Write-Host "실패: 끝나지 않은 처리가 문제 구간으로 잡히지 않음"; $failed = $true }
    if ($out -notmatch '대기 중 \(CPU \d+%\)') { Write-Host "실패: 멈춘 방식(대기 중)이 나오지 않음"; $failed = $true }
    if (-not $out.Contains("교착 상태")) { Write-Host "실패: 교착 상태로 판정하지 못함"; $failed = $true }
    if ($out -notmatch '임계 영역 → 스레드 \d+ → 임계 영역 → 스레드 \d+ \(기다리는 스레드 자신\)') { Write-Host "실패: 교착의 사슬이 나오지 않음"; $failed = $true }
    # 저장한 기록을 다시 읽어도 같아야 한다.
    $again = & "$Bin\mqmcli$bits.exe" load $file 2>&1 | Out-String
    if (-not $again.Contains("끝나지 않음")) { Write-Host "실패: 저장한 기록에 끝나지 않은 처리가 없음"; $failed = $true }
    if (-not $again.Contains("교착 상태")) { Write-Host "실패: 저장한 기록에 교착 상태가 없음"; $failed = $true }
}

# 큐 내용 추정값을 실제 값과 견준다. testtarget jam은 처리보다 빨리 post해 큐가 한도까지 밀리고,
# 실제로 밀린 수(보낸 수 - 처리한 수)를 0.2초마다 파일에 적는다. 송신자 추적 없이 맞아야 한다.
function ToSec($text) { $p = $text.Split(':'); return [int]$p[0] * 3600 + [int]$p[1] * 60 + [double]$p[2] }
foreach ($bits in 64, 32) {
    $exe = "$Bin\testtarget$bits.exe"
    if (-not (Test-Path $exe)) { continue }
    Write-Host "===== ${bits}비트 / 큐 내용 추정값과 실제 값 ====="
    $file = Join-Path $env:TEMP "mqm_jam_$bits.txt"
    Remove-Item $file -ErrorAction SilentlyContinue
    $target = Start-Process -FilePath $exe -ArgumentList "jam", "40", "`"$file`"" -PassThru
    Start-Sleep -Seconds 2
    $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 14 --queue --nocapture --nosample 2>&1 | Out-String
    $code = $LASTEXITCODE
    if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
    if ($code -ne 0) { Write-Host $out; Write-Host "실패: mqmcli 종료 코드 $code"; $failed = $true; continue }

    $truth = @()
    foreach ($line in (Get-Content $file -ErrorAction SilentlyContinue)) {
        $m = [regex]::Match($line, '^(\d\d:\d\d:\d\d\.\d+) total=(\d+) .*fail=(\d+)')
        if ($m.Success) { $truth += ,@((ToSec $m.Groups[1].Value), [int]$m.Groups[2].Value, [int]$m.Groups[3].Value) }
    }
    $rows = [regex]::Matches($out, '\[큐\] (\d\d:\d\d:\d\d\.\d+)\s+기준 ([\d.]+)초 전 합계 (\d+) / 지금 추정 (\d+)( 이상)?')
    if ($truth.Count -eq 0 -or $rows.Count -eq 0) { Write-Host $out; Write-Host "실패: 비교할 값이 없음"; $failed = $true; continue }
    Write-Host ("{0,-14} {1,8} {2,12} {3,8} {4,18} {5,10}" -f "시각", "실제", "지금(추정)", "차이", "과거 시점의 건수", "post 실패")
    $last = $null
    foreach ($r in $rows) {
        $t = ToSec $r.Groups[1].Value
        $near = $truth | Sort-Object { [math]::Abs($_[0] - $t) } | Select-Object -First 1
        $est = [int]$r.Groups[4].Value
        $lower = $r.Groups[5].Success
        Write-Host ("{0,-14} {1,8} {2,12} {3,8} {4,18} {5,10}" -f $r.Groups[1].Value, $near[1], ("$est" + $(if ($lower) { "+" } else { "" })),
            ($est - $near[1]), ("{0} ({1}초 전)" -f $r.Groups[3].Value, $r.Groups[2].Value), $near[2])
        $last = @{ est = $est; real = $near[1]; lower = $lower }
    }
    $tol = [math]::Max(100, $last.real * 0.03)
    if ($last.lower) { Write-Host "실패: 끝까지 하한값(이상)으로 남아 있음"; $failed = $true }
    elseif ([math]::Abs($last.est - $last.real) -gt $tol) {
        Write-Host "실패: 추정 $($last.est)건, 실제 $($last.real)건 (허용 오차 $([int]$tol)건)"
        $failed = $true
    }
}

if ($failed) { exit 1 }
Write-Host "동작 확인 통과"
