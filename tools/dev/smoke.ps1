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

if ($failed) { exit 1 }
Write-Host "동작 확인 통과"
