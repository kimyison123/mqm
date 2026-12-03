# 빌드 결과가 실제로 붙어서 측정하는지 확인한다 (32비트, 64비트 각각).
#   tools\dev\smoke.ps1 -Bin bin\Release
param([string]$Bin = "bin\Release")

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Bin = (Resolve-Path $Bin).Path
$failed = $false

foreach ($bits in 64, 32) {
    foreach ($scenario in "mix", "overflow") {
        Write-Host "===== ${bits}비트 / $scenario ====="
        $target = Start-Process -FilePath "$Bin\testtarget$bits.exe" -ArgumentList $scenario, 40 -PassThru
        Start-Sleep -Seconds 3
        $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 6 --post --nocapture 2>&1 | Out-String
        $code = $LASTEXITCODE
        Write-Host $out
        if (-not $target.HasExited) { Stop-Process -Id $target.Id -Force }
        if ($code -ne 0) {
            Write-Host "실패: mqmcli 종료 코드 $code"
            $failed = $true
        }
        elseif ($out -notmatch "0x[0-9A-Fa-f]{2}") {
            Write-Host "실패: 연결 결과가 출력되지 않음"
            $failed = $true
        }
    }
}

if ($failed) { exit 1 }
Write-Host "동작 확인 통과"
