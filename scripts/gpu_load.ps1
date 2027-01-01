<#
.SYNOPSIS
Run a bounded offscreen D3D12 workload alongside an independently measured player.
.EXAMPLE
./scripts/gpu_load.ps1 -SelfTest
$job = ./scripts/gpu_load.ps1 -Start -Directory .codex/load-A -AdapterIndex 0 -Seconds 180 -Hertz 20 -TargetPercent 30
try {
    # Launch the game on the same device. The fixture is already submitting.
} finally {
    $a = ./scripts/gpu_load.ps1 -Stop -Directory .codex/load-A
}
# Freeze the calibrated work for the second run.
$job = ./scripts/gpu_load.ps1 -Start -Directory .codex/load-B -AdapterIndex 0 -Seconds 180 -Hertz 20 -Draws $a.draws
try {
    # Launch the other build.
} finally {
    $b = ./scripts/gpu_load.ps1 -Stop -Directory .codex/load-B
}
.EXAMPLE
# Invoke after each -Stop. Use active frame windows, not full-process averages.
./scripts/gpu_load.ps1 -Inspect -Directory .codex/load-A -Runtime "$runA/.codex/qa/runtime"
./scripts/gpu_load.ps1 -Inspect -Directory .codex/load-B -Runtime "$runB/.codex/qa/runtime" -Reference .codex/load-A/load-audit.json
.NOTES
Use the same PowerShell parent, adapter and fresh directories. Seconds is a
watchdog, not an instruction to continue after the parent exits. Precompile
with -Probe. Each packet draws Draws blended fullscreen layers in one draw.
At most two packets may be outstanding. qpc_observed is the CPU fence
observation time, an upper bound on completion, not a GPU execution timer.
The auto target is an estimate based on warm GPU timestamps. These include
preemption and are not a utilization guarantee. Compare submissions using
packets.csv inside the game's actual QPC interval. Missing slots, device
changes and dissimilar delivered work invalidate a matched A/B comparison.
-Inspect streams CSVs with Python 3.9+. It rejects gaps in host frame
records, truncated packets, mismatched devices or clocks, and deviations
from requested or reference throughput above TolerancePercent (2.5 by
default). Review maxGapMs as well: a valid mean can still hide jitter.
The device reference includes its LUID, so pair captures in one boot.
nodes.csv records the busiest node, with -1 for unavailable observations.
#>
[CmdletBinding(DefaultParameterSetName='Start')]
param(
    [Parameter(Mandatory,ParameterSetName='Probe')][switch]$Probe,
    [Parameter(Mandatory,ParameterSetName='SelfTest')][switch]$SelfTest,
    [Parameter(Mandatory,ParameterSetName='Start')][switch]$Start,
    [Parameter(Mandatory,ParameterSetName='Inspect')][switch]$Inspect,
    [Parameter(Mandatory,ParameterSetName='Inspect')][string]$Runtime,
    [Parameter(ParameterSetName='Inspect')][ValidateRange(0,10)][double]$TolerancePercent=2.5,
    [Parameter(ParameterSetName='Inspect')][string]$Reference,
    [Parameter(Mandatory,ParameterSetName='Stop')][switch]$Stop,
    [Parameter(Mandatory,ParameterSetName='Start')]
    [Parameter(Mandatory,ParameterSetName='Inspect')]
    [Parameter(Mandatory,ParameterSetName='Stop')][string]$Directory,
    [Parameter(Mandatory,ParameterSetName='Start')][ValidateRange(0,99999)][int]$AdapterIndex,
    [Parameter(Mandatory,ParameterSetName='Start')][ValidateRange(1,7200)][int]$Seconds,
    [Parameter(ParameterSetName='Start')][ValidateRange(8,60)][int]$Hertz=30,
    [Parameter(ParameterSetName='Start')][ValidateRange(0,96)][int]$Draws=0,
    [Parameter(ParameterSetName='Start')][ValidateRange(1,50)][int]$TargetPercent=30
)
$ErrorActionPreference='Stop'
if([Environment]::OSVersion.Platform -ne 'Win32NT' -or ![Environment]::Is64BitProcess){throw 'Use 64-bit Windows PowerShell or pwsh'}
if($Inspect){
    $audit=Join-Path $Directory 'load-audit.json'
    $opts=@('-B',"$PSScriptRoot/gpu_load.py",$Directory,$Runtime,$TolerancePercent.ToString([Globalization.CultureInfo]::InvariantCulture))
    if($Reference){$opts+=@('--reference',$Reference)}
    & python @opts
    if($LASTEXITCODE){throw "GPU load audit failed. See $audit"}
    Get-Content -LiteralPath $audit -Raw | ConvertFrom-Json
    return
}
if($Start -or $Stop){
    $Directory=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Directory)
    $ready=Join-Path $Directory 'ready.json'
    $report=Join-Path $Directory 'load.json'
    $marker=Join-Path $Directory 'stop.flag'
    $errors=Join-Path $Directory 'error.log'
}
if($Stop){
    $job=Get-Content -LiteralPath $ready -Raw | ConvertFrom-Json
    if($job.schema -ne 'fuya.load.1' -or !$job.pid){throw 'Invalid load directory'}
    if(!(Test-Path -LiteralPath $report)){
        [IO.File]::WriteAllText($marker,'stop')
        $wait=[Diagnostics.Stopwatch]::StartNew()
        while(!(Test-Path -LiteralPath $report)){
            if($wait.Elapsed.TotalSeconds -gt 10 -or (Get-Item -LiteralPath $errors).Length){
                throw "GPU fixture incomplete. See $errors"
            }
            Start-Sleep -Milliseconds 50
        }
    }
    $summary=Get-Content -LiteralPath $report -Raw | ConvertFrom-Json
    if($summary.pid -ne $job.pid -or $summary.startQpc -ne $job.startQpc -or
       $summary.packets -lt 1 -or $summary.slots -ne ($summary.packets+$summary.skipped) -or
       $summary.layers -ne ($summary.packets*$job.draws) -or $summary.draws -ne $job.draws -or
       $summary.endQpc -le $job.firstQpc -or $summary.reason -eq 'parent'){throw 'Invalid or abandoned GPU run'}
    $summary
    return
}
$build=Join-Path (Split-Path $PSScriptRoot -Parent) '.codex/trace-tools'
[void][IO.Directory]::CreateDirectory($build)
$source=Join-Path $PSScriptRoot 'gpu_load.cpp'
$stamp=(Get-FileHash -LiteralPath $source).Hash.Substring(0,16)
$tool=Join-Path $build "fuya-load-$stamp.exe"
if(!(Test-Path -LiteralPath $tool)){
    $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $install=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if(!$install){throw 'MSVC x64 required'}
    $dev=Join-Path $install 'Common7/Tools/Launch-VsDevShell.ps1'
    $tmp=Join-Path $build "load-compile-$PID"
    $oldTmp=$env:TMP
    $oldTemp=$env:TEMP
    $env:TMP=$env:TEMP=$build
    Push-Location $build
    try{
        & $dev -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Host
        & cl.exe /nologo /std:c++20 /O2 /W4 /EHsc /utf-8 $source "/Fo$tmp.obj" "/Fe$tmp.exe" | Out-Host
        if($LASTEXITCODE){throw 'GPU load compilation failed'}
        if(!(Test-Path -LiteralPath $tool)){Move-Item -LiteralPath "$tmp.exe" -Destination $tool}
    }finally{
        Pop-Location
        $env:TMP=$oldTmp
        $env:TEMP=$oldTemp
    }
}
if($Probe){$tool;return}
if($SelfTest){
    & $tool selftest
    if($LASTEXITCODE){throw 'GPU fixture unit test failed'}
    & python -B "$PSScriptRoot/gpu_load.py" --selftest
    if($LASTEXITCODE){throw 'GPU fixture audit checks failed'}
    Write-Host 'GPU fixture timing, bounds and audit checks passed'
    return
}
if($Draws -and $PSBoundParameters.ContainsKey('TargetPercent')){throw 'Choose fixed layers or an automatic estimate'}
if(Test-Path -LiteralPath $Directory){throw 'Supply a new directory for each GPU run'}
[void](New-Item -Path $Directory -ItemType Directory)
$params=@('run',$AdapterIndex,$Seconds,$Hertz,$Draws,$TargetPercent,$PID)
$child=Start-Process -FilePath $tool -WorkingDirectory $Directory -ArgumentList $params -WindowStyle Hidden -PassThru -RedirectStandardError $errors
$wait=[Diagnostics.Stopwatch]::StartNew()
try{
    while(!(Test-Path -LiteralPath $ready)){
        if($child.HasExited -or $wait.Elapsed.TotalSeconds -gt 60){throw "GPU fixture did not start. See $errors"}
        Start-Sleep -Milliseconds 50
    }
    $job=Get-Content -LiteralPath $ready -Raw | ConvertFrom-Json
    if($job.pid -ne $child.Id -or $job.adapter -ne $AdapterIndex -or $job.hertz -ne $Hertz -or
       ($Draws -and $job.draws -ne $Draws)){throw 'Invalid fixture identity'}
    $job
}catch{
    [IO.File]::WriteAllText($marker,'stop')
    throw
}finally{
    $child.Dispose()
}
