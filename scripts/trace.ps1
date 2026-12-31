<#
.SYNOPSIS
Capture optional Windows scheduling events and join them to Fuya runtime frames.
.EXAMPLE
./scripts/trace.ps1 -Probe
./scripts/trace.ps1 -SelfTest
.EXAMPLE
$env:FUYA_ETW='2'
./scripts/build.ps1 -RuntimeSeconds 120 -RuntimeBodies 1024 -TraceSteps -RequireNativeOutput
Remove-Item Env:FUYA_ETW
./scripts/trace.ps1 -Runtime '.../.codex/qa/runtime' -RequireFrames
.EXAMPLE
# Optional. Precompile with -Probe, then attach immediately after starting Court.
./scripts/trace.ps1 -Runtime $runtimeDir -ProcessId $child.Id -Seconds 120
# After the player exits run the join. Missing system data remains unavailable.
./scripts/trace.ps1 -Runtime $runtimeDir -RequireSystem
.NOTES
Windows x64 and MSVC with the Windows SDK. No elevation or global session changes.
FUYA_ETW=1 enables a private 128 MiB ring of engine QPC frame records.
FUYA_ETW=2 adds in-process DXGI Events and D3D12 Devices. Keep ETLs private.
Use a new directory for every capture. A circular log may only cover the tail.
Only main-thread API intervals are joined. The maximum complete call is attributed
to the frame containing its entry. Elapsed time may include preemption and waiting.
It must not be interpreted as GPU execution duration. A DXG queue
packet lifetime spans enqueue to completion and can overlap other packets.
Optional system capture needs Windows permission for a system logger. Data
only covers the selected thread and QueuePacket v1 with matching context and
sequence from this process. No thread names, foreign PIDs or raw kernel ETLs.
No state is inferred before the first or after the last scheduler transition.
cpu_ready_observed_ms is the observed runnable subset of cpu_off_ms.
References
https://learn.microsoft.com/windows/win32/etw/cswitch
https://learn.microsoft.com/windows/win32/etw/readythread
https://github.com/GameTechDev/PresentMon/blob/main/PresentData/PresentMonTraceSession.cpp
#>
[CmdletBinding(DefaultParameterSetName='Read')]
param(
    [Parameter(Mandatory,ParameterSetName='Probe')][switch]$Probe,
    [Parameter(Mandatory,ParameterSetName='SelfTest')][switch]$SelfTest,
    [Parameter(Mandatory,ParameterSetName='Read')]
    [Parameter(Mandatory,ParameterSetName='Capture')][string]$Runtime,
    [Parameter(Mandatory,ParameterSetName='Capture')][ValidateRange(1,2147483647)][int]$ProcessId,
    [Parameter(ParameterSetName='Capture')][ValidateRange(1,7200)][int]$Seconds=120,
    [Parameter(ParameterSetName='Read')][switch]$RequireFrames,
    [Parameter(ParameterSetName='Read')]
    [Parameter(ParameterSetName='Probe')]
    [Parameter(ParameterSetName='Capture')][switch]$RequireSystem
)
$ErrorActionPreference='Stop'
if([Environment]::OSVersion.Platform -ne 'Win32NT' -or ![Environment]::Is64BitProcess){throw 'Use 64-bit Windows PowerShell or pwsh'}
$source=Join-Path $PSScriptRoot 'trace.cpp'
$build=Join-Path (Split-Path $PSScriptRoot -Parent) '.codex/trace-tools'
[void][IO.Directory]::CreateDirectory($build)
$stamp=(Get-FileHash -LiteralPath $source).Hash.Substring(0,16)
$tool=Join-Path $build "fuya-trace-$stamp.exe"
if(!(Test-Path -LiteralPath $tool)){
    if($ProcessId){throw 'Run scripts/trace.ps1 -Probe before launching the player'}
    $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $install=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if(!$install){throw 'MSVC x64 required'}
    $dev=Join-Path $install 'Common7/Tools/Launch-VsDevShell.ps1'
    $tmp=Join-Path $build "compile-$PID"
    $oldTmp=$env:TMP
    $oldTemp=$env:TEMP
    $env:TMP=$env:TEMP=$build
    Push-Location $build
    try{
        & $dev -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Host
        & cl.exe /nologo /std:c++20 /O2 /W4 /EHsc /utf-8 $source "/Fo$tmp.obj" "/Fe$tmp.exe" | Out-Host
        if($LASTEXITCODE){throw 'Failed to compile Fuya ETW reader'}
        Move-Item -LiteralPath "$tmp.exe" -Destination $tool
    }finally{
        Pop-Location
        $env:TMP=$oldTmp
        $env:TEMP=$oldTemp
    }
}
if($SelfTest -or $Probe){
    $action=if($Probe){'probe'}else{'selftest'}
    $result=& $tool $action
    if($LASTEXITCODE){throw 'ETW diagnostic failed'}
    $status=$result|ConvertFrom-Json
    $status
    if($Probe -and $RequireSystem -and (!$status.systemAvailable -or !$status.gpuAvailable -or $status.stopError)){
        throw "System ETW unavailable. Win32 $($status.systemError), DxgKrnl $($status.gpuError)"
    }
    return
}
$Runtime=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Runtime)
$system=Join-Path $Runtime 'system-status.json'
$privateLog=Join-Path $Runtime 'etw-status.json'
if($ProcessId){
    $child=Get-Process -Id $ProcessId
    $thread=$child.Threads|Sort-Object StartTime|Select-Object -First 1
    if(!$thread){throw 'No main thread'}
    & $tool capture $Runtime $ProcessId $thread.Id $Seconds
    if($LASTEXITCODE){throw 'Capture failed'}
    $status=Get-Content -LiteralPath $system -Raw | ConvertFrom-Json
    $status
    if($RequireSystem -and (!$status.systemAvailable -or !$status.gpuAvailable -or $status.stopError -or $status.consumerError -or
            $status.consumerFault -or $status.eventsLost -or $status.buffersLost -or !$status.switches -or !$status.queueEnds)){
        throw 'Missing system ETW coverage. Inspect system-status.json'
    }
    return
}
$process=0
$api=$cpu=$gpu=$thread=$begin=$end=0
$markerStatus=$systemStatus=$null
if(Test-Path -LiteralPath $privateLog){
    $markerStatus=Get-Content -LiteralPath $privateLog -Raw | ConvertFrom-Json
    if(!$markerStatus.sessionError -and !$markerStatus.frameError -and !$markerStatus.stopError -and $markerStatus.attempts){
        $process=$markerStatus.pid
        $api=[int]($markerStatus.apiRequested -and !$markerStatus.dxgiError -and !$markerStatus.d3d12Error)
    }
}
if(Test-Path -LiteralPath $system){
    $systemStatus=Get-Content -LiteralPath $system -Raw|ConvertFrom-Json
    if($process -and $systemStatus.pid -ne $process){throw 'Trace process mismatch'}
    if(!$systemStatus.consumerFault -and !$systemStatus.consumerError -and !$systemStatus.eventsLost -and !$systemStatus.buffersLost -and !$systemStatus.stopError){
        $cpu=[int]($systemStatus.systemAvailable -and $systemStatus.switches -gt 0)
        $gpu=[int]($systemStatus.gpuAvailable -and $systemStatus.queueEnds -gt 0 -and !$systemStatus.overflow -and !$systemStatus.badTime -and !$systemStatus.duplicates -and !$systemStatus.unsupported)
        $thread=$systemStatus.tid
        $begin=$systemStatus.start
        $end=$systemStatus.end
    }
}
if(!$process -and !$cpu -and !$gpu){throw 'No usable ETW measurements. Check capture status files, FUYA_ETW and OS permissions'}
$result=& $tool analyze $Runtime $process $api $cpu $gpu $thread $begin $end
if($LASTEXITCODE){throw 'ETW join failed'}
$stats=$result|ConvertFrom-Json
$full=($stats.frames -gt 0 -and $stats.markers -eq $stats.frames -and $stats.frames -eq $markerStatus.attempts -and
    !$markerStatus.eventsLost -and !$markerStatus.buffersLost -and !$markerStatus.writeErrors -and
    !$stats.readerLostBuffers -and !$stats.readerLostEvents)
$summary=[ordered]@{
    schema='fuya.etw.1'
    allFrameMarkers=$full
    apiEnabled=[bool]$api
    cpuObserved=($stats.cpuCompleteFrames -gt 0)
    queueObserved=($stats.packetsCompleted -gt 0)
    metrics=$stats
    privateSession=$markerStatus
    systemSession=$systemStatus
}
$summary|ConvertTo-Json -Depth 5|Set-Content -LiteralPath (Join-Path $Runtime 'trace-summary.json') -Encoding UTF8
[pscustomobject]$summary
if($RequireFrames -and !$full){throw 'Frame ETW coverage incomplete or wrapped'}
if($RequireSystem -and (!$summary.cpuObserved -or !$summary.queueObserved)){throw 'System trace lacks CPU or GPU coverage'}
