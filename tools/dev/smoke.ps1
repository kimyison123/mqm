# 빌드 결과가 실제로 붙어서 측정하는지 확인한다 (32비트, 64비트 각각).
#   tools\dev\smoke.ps1 -Bin bin\Release
param([string]$Bin = "bin\Release")

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Bin = (Resolve-Path $Bin).Path
$failed = $false

# 대상, 시나리오, 요약 줄에서 0보다 커야 하는 값 (정규식의 첫 번째 묶음)
$cases = @(
    @{ exe = "testtarget"; scenario = "mix";      checks = @('Posted ([\d,]+),', 'Sent ([\d,]+),') },
    @{ exe = "testtarget"; scenario = "sent";     checks = @('Sent ([\d,]+),') },
    @{ exe = "testtarget"; scenario = "idle";     checks = @('펌프 밖 ([\d,]+),') },
    @{ exe = "testtarget"; scenario = "overflow"; checks = @('Posted ([\d,]+),', '한도 초과 ([\d,]+)건\)') },
    @{ exe = "mqmdemo";    scenario = "mix";      checks = @('Posted ([\d,]+),', 'Sent ([\d,]+),', 'Post 호출 ([\d,]+),') }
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
        $out = & "$Bin\mqmcli$bits.exe" attach $target.Id --sec 5 --post --nocapture 2>&1 | Out-String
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
