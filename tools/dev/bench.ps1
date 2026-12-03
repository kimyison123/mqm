# mqm을 붙였을 때 대상 프로그램이 얼마나 느려지는지 잰다.
#   tools\dev\bench.ps1 -Bin bin\Release
# testtarget의 bench 시나리오가 메시지 1건당 시간(ns)을 파일에 쓰고, 여기서는 붙이는 방식별로 중앙값을 비교한다.
param([string]$Bin = "bin\Release")

$ErrorActionPreference = "Stop"
$Bin = (Resolve-Path $Bin).Path

$modes = @(
    @{ name = "붙이지 않음";                 args = $null },
    @{ name = "기본";                        args = @() },
    @{ name = "송신자 추적 켬";              args = @("--post") },
    @{ name = "시스템 루프 기록 (GETMESSAGE 훅)"; args = @("--sysloops") },
    @{ name = "Sent 하나씩 측정 (CALLWNDPROC 훅)"; args = @("--sent") }
)

function Median($values) {
    $sorted = @($values | Sort-Object)
    if ($sorted.Count -eq 0) { return 0 }
    return $sorted[[int][math]::Floor($sorted.Count / 2)]
}

foreach ($bits in 64, 32) {
    $exe = "$Bin\testtarget$bits.exe"
    if (-not (Test-Path $exe)) { continue }
    Write-Host ""
    Write-Host "===== ${bits}비트: 1건당 시간 (ns, 중앙값) ====="
    Write-Host ("{0,-34} {1,12} {2,14} {3,18}" -f "방식", "PostMessage", "꺼내서 처리", "SendMessage(같은 스레드)")
    $base = $null
    foreach ($mode in $modes) {
        $file = Join-Path $env:TEMP "mqm_bench_$bits.txt"
        Remove-Item $file -ErrorAction SilentlyContinue
        $target = Start-Process -FilePath $exe -ArgumentList "bench", "13", "`"$file`"" -PassThru
        Start-Sleep -Seconds 2
        if ($null -ne $mode.args) {
            $cliArgs = @("attach", $target.Id, "--sec", "8", "--nocapture", "--noprobe") + $mode.args
            & "$Bin\mqmcli$bits.exe" @cliArgs 2>&1 | Out-Null
        } else {
            Start-Sleep -Seconds 8
        }
        $target.WaitForExit(15000) | Out-Null
        if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }

        $post = @(); $pump = @(); $send = @()
        foreach ($line in (Get-Content $file -ErrorAction SilentlyContinue)) {
            $m = [regex]::Match($line, 't=(\d+) post=(\d+) pump=(\d+) send=(\d+)')
            if (-not $m.Success) { continue }
            $t = [int]$m.Groups[1].Value
            if ($t -lt 4000 -or $t -gt 9000) { continue }   # 붙어 있는 구간만
            $post += [int]$m.Groups[2].Value; $pump += [int]$m.Groups[3].Value; $send += [int]$m.Groups[4].Value
        }
        $row = @{ post = (Median $post); pump = (Median $pump); send = (Median $send) }
        if ($null -eq $base) { $base = $row }
        Write-Host ("{0,-34} {1,12} {2,14} {3,18}   (+{4} / +{5} / +{6}, 표본 {7})" -f $mode.name, $row.post, $row.pump, $row.send,
            ($row.post - $base.post), ($row.pump - $base.pump), ($row.send - $base.send), $post.Count)
    }
}
