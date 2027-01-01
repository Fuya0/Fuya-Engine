param([switch]$HardwareMatrix,[string]$RecommendAdapter,[ValidateRange(-1,99999)][int]$AdapterIndex=-1,[string[]]$HardwareReports,[switch]$RequireNativeOutput,
    [switch]$TraceEtw,[switch]$TraceSystem,[switch]$Adaptive,[switch]$RequireNativeFrame,[ValidateRange(1,15)][int]$HardwareRounds=1,[string]$ReferenceMatrix,
    [ValidateRange(0,7200)][int]$RuntimeSeconds=0,[ValidateSet(0,256,1024)][int]$RuntimeBodies=1024,[switch]$TraceSteps,[switch]$RequireNative,[switch]$TraceAllocations,[switch]$RequireStable60,
    [switch]$CpuBudget,[string]$BaselineTest,[ValidateRange(60,600)][int]$TrialSeconds=60,
    [ValidateRange(0,7200)][int]$BudgetSoakSeconds=0,[long]$CpuMask=15,[ValidateRange(0,8)][int]$LoadThreads=3,
    [switch]$MemoryCheck,[ValidateRange(0,7200)][int]$StabilitySeconds=0,[switch]$SkipTests,[switch]$CoreOnly,[switch]$Headless,[switch]$PlayerOnly,[switch]$Acceptance,[switch]$Performance,[string]$ReferenceCourt,[ValidateSet(3,5,7,9)][int]$Pairs=7,
    [ValidateRange(0,1800)][int]$SoakSeconds=0,[ValidateSet('Auto','Integrated','Discrete','High')][string]$GpuTier='Auto')
$ErrorActionPreference='Stop'
if($args.Count){throw "Unexpected arguments: $args"}
if(($TraceEtw -or $TraceSystem) -and !$RuntimeSeconds){throw 'ETW requires -RuntimeSeconds'}
if($HardwareRounds -gt 1 -or $ReferenceMatrix){
    if(!$HardwareMatrix -and $AdapterIndex -lt 0){throw 'Hardware rounds require -HardwareMatrix or -AdapterIndex'}
    $RequireNativeFrame=[switch]$true
}
if($Adaptive){
    if(!$RuntimeSeconds){throw 'Use -Adaptive with -RuntimeSeconds'}
    $RequireNativeFrame=[switch]$true
}
if($RequireNativeFrame){$RequireNativeOutput=[switch]$true}
if($HardwareMatrix -and $AdapterIndex -ge 0){throw 'Select one adapter or the full matrix'}
if($HardwareMatrix -or $AdapterIndex -ge 0 -or $RequireNativeOutput){$RequireNative=[switch]$true}
if($RuntimeSeconds -and ($RuntimeSeconds -lt 20 -or $CpuBudget -or $CoreOnly -or $Headless -or $PlayerOnly -or $Acceptance -or $MemoryCheck)){
    throw 'RuntimeSeconds requires a FULL desktop build and 20 to 7200 seconds'
}
if(!$RuntimeSeconds -and ($RequireNative -or $TraceAllocations -or $RequireStable60 -or $PSBoundParameters.ContainsKey('RuntimeBodies'))){throw 'Specify -RuntimeSeconds'}
if($TraceSteps -and !$RuntimeSeconds -and !$CpuBudget -and !$Headless){throw 'Tracing requires -Headless, -CpuBudget or -RuntimeSeconds'}
$root=Split-Path -Parent $PSScriptRoot
$work=Join-Path $root '.codex'
$source=Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw
if($source -notmatch 'project\(FuyaEngine\s+VERSION\s+(\d+\.\d+\.\d+)'){throw 'Missing engine version'}
$version=$Matches[1]
if($MemoryCheck -and ($SkipTests -or $Acceptance -or $Headless -or $CoreOnly -or $PlayerOnly -or $StabilitySeconds)){throw 'MemoryCheck is a separate test profile'}
if($StabilitySeconds -and (!$Headless -or $SkipTests)){throw 'Use -Headless -StabilitySeconds N for an isolated run'}
if(([int]$CoreOnly.IsPresent+[int]$Headless.IsPresent+[int]$PlayerOnly.IsPresent+[int]$Acceptance.IsPresent) -gt 1 -or ($Acceptance -and $SkipTests)){
    throw 'Choose one build profile. Acceptance always runs all tests.'
}
if(($Performance -or $ReferenceCourt -or $SoakSeconds) -and !$Acceptance){throw 'Performance requires -Acceptance'}
if($ReferenceCourt -or $SoakSeconds){$Performance=$true}
if($Performance -and !$SoakSeconds){$SoakSeconds=240}
# Match every first-party build, test and packaging input, including shaders,
# resources and licenses. Generated outputs and third-party trees live in .codex.
# Stable, path-free export for comparing equivalent workloads on other hosts.
function Get-FuyaMachine([int]$vendor,[int]$device) {
    $cpu=[ordered]@{arch=[string][Runtime.InteropServices.RuntimeInformation]::OSArchitecture;logical=[Environment]::ProcessorCount;model='unknown';cores=0}
    $gpu=[ordered]@{vendor=$vendor;device=$device;model='unknown';driver='unknown'}
    try {
        $processors=@(Get-CimInstance Win32_Processor -ErrorAction Stop)
        if($processors.Count){
            $cpu.model=($processors.Name|Sort-Object -Unique) -join ' + '
            $cpu.cores=[int](($processors|Measure-Object NumberOfCores -Sum).Sum)
        }
        # Display order in WMI is not DXGI order. Never pick the first entry
        # as the renderer, especially on a hybrid or remote display.
        $match='VEN_{0:X4}&DEV_{1:X4}' -f $vendor,$device
        $found=@(Get-CimInstance Win32_VideoController -ErrorAction Stop|Where-Object {$_.PNPDeviceID -match $match})
        if($found.Count -eq 1){$gpu.model=$found[0].Name;$gpu.driver=$found[0].DriverVersion}
    }catch{Write-Verbose "Optional host inventory unavailable"}
    [pscustomobject]@{platform=[Environment]::OSVersion.Version.ToString();cpu=$cpu;gpu=$gpu}
}

function Get-FuyaContentId {
    $folder=Join-Path $build 'Release/assets/gallery'
    $parts=foreach($file in Get-ChildItem -LiteralPath $folder -File -Recurse|Sort-Object FullName){
        $file.FullName.Substring($folder.Length+1).Replace('\','/')+' '+(Get-FileHash -LiteralPath $file.FullName).Hash
    }
    if(!$parts){throw 'No gallery assets'}
    $parts+=@((Get-FileHash -LiteralPath "$root/studio/ruins.cpp").Hash)
    $digest=[Security.Cryptography.SHA256]::Create()
    try { [BitConverter]::ToString($digest.ComputeHash([Text.Encoding]::UTF8.GetBytes(($parts -join "|")))).Replace('-','') }
    finally {$digest.Dispose()}
}

function Export-FuyaHardwareComparison([string[]]$paths) {
    if(!$paths.Count){throw 'Supply hardware.json reports'}
    $key=$null
    $rows=foreach($file in $paths){
        $d=Get-Content -LiteralPath $file -Encoding UTF8 -Raw|ConvertFrom-Json
        $s=$d.metrics
        if($d.schema -cne 'fuya.runtime.1' -or $d.protocol.scene -cne 'Court' -or $d.valid -ne $true -or
           !$d.host.cpu.model -or [int]$d.host.gpu.vendor -le 0 -or [int]$d.host.gpu.device -le 0 -or
           $d.protocol.content -notmatch '^[0-9A-Fa-f]{64}$' -or $d.game -notmatch '^[0-9A-Fa-f]{64}$' -or
           [int]$d.protocol.backend -ne 12 -or [int]$d.protocol.render -le 0 -or [int]$d.protocol.resolve -le 0 -or
           [int]$d.protocol.seconds -lt 20 -or [int]$s.frames -lt 2 -or [int]$s.native -ne [int]$s.frames){
            throw "Incomplete or incompatible hardware result $file"
        }
        foreach($name in 'mean','p99','low','peak'){
            $value=[double]$s.$name
            if([double]::IsNaN($value) -or [double]::IsInfinity($value) -or $value -le 0){throw "Invalid measurement $name"}
        }
        $fields='scene','content','seconds','bodies','steps','audit','render','resolve','backend','preset'
        $current=($fields|ForEach-Object {
            if($null -eq $d.protocol.$_){throw "Missing test condition $_"}
            "$_=$($d.protocol.$_)"
        }) -join ';'
        $current+=';etw='+$(if($d.protocol.etw){$d.protocol.etw}else{'off'})
        $current+=';systemTrace='+[bool]$d.protocol.systemTrace
        if($key -and $key -cne $current){throw 'Cannot compare different scenes, dimensions, durations, workloads or profiling modes'}
        $key=$current
        [pscustomobject]@{version=$d.version;cpu=$d.host.cpu.model;logical=$d.host.cpu.logical;gpu=$d.host.gpu.model
            vendor=$d.host.gpu.vendor;device=$d.host.gpu.device;driver=$d.host.gpu.driver;uma=$d.uma
            frames=$s.frames;fps=$s.mean;p99_ms=$s.p99;low_fps=$s.low;peak_ms=$s.peak;bursts=$s.bursts;over100=$s.over100
            dropped_ms=$s.dropped;fences50=$s.fences50;native_output=$s.output;timing_frames=$s.timing
            active_native_only=$s.activeOnly;hud_frames=$s.hudFrames;segmented_frames=$s.segmentedFrames
            copy_bytes=$s.copyBytes;field_reuse=$s.fieldReuse;longest=$s.longest;over50=$s.over50
            bridge_targets=$s.bridgeTargets;bridge_flushes=$s.bridgeFlushes;private_drift_mib=$s.drift
            worker_limit=$s.limit;peak_helpers=$s.peakHelpers;stable60=$d.stable60;binary=$d.game}
    }
    $folder=Join-Path $work ('hardware/'+[datetime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
    [void][IO.Directory]::CreateDirectory($folder)
    $rows|Export-Csv "$folder/comparison.csv" -NoTypeInformation -Encoding UTF8
    $key|Set-Content "$folder/protocol.txt" -Encoding UTF8
    Write-Host "Hardware comparison $folder"
}
function Get-FuyaAdapterInventory {
    $inventory=Join-Path $work ('hardware/'+[datetime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')+'-probe')
    [void][IO.Directory]::CreateDirectory($inventory)
    $app=Join-Path $build 'Release/FuyaPlayer.exe'
    $probe=Start-Process -FilePath $app -WindowStyle Hidden -PassThru -WorkingDirectory $inventory -ArgumentList '--probe-adapters'
    if(!$probe.WaitForExit(60000)){$probe.Kill();throw 'DXGI probe timeout'}
    if($probe.ExitCode){throw 'DXGI probe failed'}
    $available=@(Import-Csv "$inventory/.codex/qa/adapters.csv"|Where-Object {[int]$_.dx12 -eq 1 -and [int]$_.software -eq 0})
    return [pscustomobject]@{path=$inventory;devices=$available}
}

if($RecommendAdapter){
    if($PSBoundParameters.Count -ne 1){throw 'Request an adapter recommendation separately'}
    $build=Join-Path $work 'build'
    $inputMatrix=Get-Content -LiteralPath $RecommendAdapter -Raw -Encoding UTF8|ConvertFrom-Json
    if($inputMatrix.protocol.content -ne (Get-FuyaContentId)){throw 'Gallery inputs changed. Rerun the hardware matrix.'}
    $probe=Get-FuyaAdapterInventory
    $devices=@($probe.devices|Group-Object vendor,device,subsystem,revision,dedicated_mib|ForEach-Object {$_.Group[0]})
    $hosts=@(foreach($gpu in $devices){
        [pscustomobject]@{index=[int]$gpu.index; host=(Get-FuyaMachine ([int]$gpu.vendor) ([int]$gpu.device))}
    })
    $list=Join-Path $probe.path 'devices.json'
    $choice=Join-Path $probe.path 'recommendation.json'
    ConvertTo-Json -InputObject $hosts -Depth 6|Set-Content -LiteralPath $list -Encoding UTF8
    & python -B "$PSScriptRoot/benchmark.py" --recommend $RecommendAdapter --inventory $list --out $choice
    if($LASTEXITCODE){throw 'No matching local benchmark. Re-run the matrix.'}
    Get-Content -LiteralPath $choice -Encoding UTF8 -Raw|ConvertFrom-Json
    return
}

if($HardwareReports){
    if($RuntimeSeconds -or $CpuBudget -or $Acceptance -or $StabilitySeconds -or $MemoryCheck){throw 'Compare saved hardware results separately'}
    Export-FuyaHardwareComparison $HardwareReports
    return
}
function Write-FuyaHardwareSnapshot($s,[string]$dir,[string]$hash,[bool]$valid,[bool]$stable,[double]$drift) {
    if([int]$s.backend -ne 12 -or [int]$s.software -or [long]$s.native_frames -ne [long]$s.frames){return}
    $machine=Get-FuyaMachine ([int]$s.gpu_vendor) ([int]$s.gpu_device)
    $profile=foreach($name in 'PREPASS','VRS','ASYNC','GPU_MATERIALS','RESIDENT','QUEUE_LIMIT','FRAME_PRIORITY','LOD','NATIVE_PRESENT','NATIVE_HUD'){
        $value=[Environment]::GetEnvironmentVariable("FUYA_$name")
        if($null -ne $value){
            if($value -notmatch '^(auto|[0-9]{1,8})$'){throw "Unsupported hardware profile switch FUYA_$name"}
            "$name=$value"
        }
    }
    $mode=if($Adaptive){'bounded-800-864-v1'}else{'fixed-v1'}
    $profile=$mode+','+($profile -join ',')
    $traceMode=if($TraceEtw){'2'}elseif($env:FUYA_ETW -in '1','2'){$env:FUYA_ETW}else{'off'}
    $protocol=[ordered]@{scene='Court';content=(Get-FuyaContentId);seconds=$RuntimeSeconds;bodies=$RuntimeBodies
        steps=[bool]$TraceSteps;audit=[bool]$TraceAllocations;render=[int]$s.render_edge;resolve=[int]$s.resolve_edge
        backend=[int]$s.backend;preset=$profile;etw=$traceMode;systemTrace=[bool]$TraceSystem}
    $metrics=[ordered]@{frames=[long]$s.frames;native=[long]$s.native_frames;output=[long]$s.native_output
        timing=[long]$s.native_timing;bridgeTargets=[long]$s.bridge_targets;bridgeFlushes=[long]$s.bridge_flushes
        mean=[double]$s.mean_fps;p99=[double]$s.p99_ms;low=[double]$s.low_fps;peak=[double]$s.peak_ms
        bursts=[long]$s.bursts_60;over100=[long]$s.over100;dropped=[double]$s.dropped_ms;fences50=[long]$s.fences50
        longest=[long]$s.longest_60;over50=[long]$s.over50;activeOnly=[long]$s.active_native_only
        hudFrames=[long]$s.hud_frames;segmentedFrames=[long]$s.segmented_frames;copyBytes=[long]$s.copy_bytes
        copyBatches=[long]$s.copy_batches;copyWaits=[long]$s.copy_waits;fieldReuse=[long]$s.field_reuse
        drift=$drift;directFields=[long]$s.direct_fields;directFieldBytes=[long]$s.direct_field_bytes
        sharedFrames=[long]$s.shared_frames;scaleChanges=[int]$s.scale_changes;minimum=[int]$s.low_edge
        limit=[int]$s.helper_limit;peakHelpers=[int]$s.peak_helpers}
    $path=Join-Path $dir 'hardware.json'
    [ordered]@{schema='fuya.runtime.1';version=$version;game=$hash;protocol=$protocol;host=$machine;adapter=[int]$s.adapter_index
        uma=[int]$s.uma;dedicatedMiB=[int]$s.dedicated_mib;stable60=$stable;valid=$valid;metrics=$metrics}|
        ConvertTo-Json -Depth 6|Set-Content -LiteralPath $path -Encoding UTF8
    return $path
}
function Invoke-FuyaHardwareTrials {
    $probe=Get-FuyaAdapterInventory
    $inventory=$probe.path
    $available=$probe.devices
    if($AdapterIndex -ge 0){$available=@($available|Where-Object {[int]$_.index -eq $AdapterIndex})}
    if(!$available.Count){throw 'No supported physical DX12 adapter selected'}
    # Virtual displays may expose the same GPU multiple times. One run per
    # device configuration by default, with explicit index selection for twins.
    $devices=@($available|Group-Object vendor,device,subsystem,revision,dedicated_mib|ForEach-Object {$_.Group[0]})
    $previousDevice=$env:FUYA_DXGI_ADAPTER
    $reports=@();$issues=@()
    try{
        $ordered=@($devices)
        for($round=0;$round -lt $HardwareRounds;$round++){
            # Alternate card order to reduce warm-up and time-of-run bias.
            if($round){[array]::Reverse($ordered)}
            foreach($gpu in $ordered){
                $env:FUYA_DXGI_ADAPTER=$gpu.index
                Write-Host "Testing DXGI $($gpu.index) vendor $($gpu.vendor) device $($gpu.device)"
                try {
                    $trial=Invoke-FuyaRuntimeStress
                    if(!$trial){throw 'Missing hardware report'}
                    $reports+=$trial
                }catch{
                    $issues+="DXGI $($gpu.index) - $($_.Exception.Message)"
                    Write-Warning $issues[-1]
                }
            }
        }
    }finally{$env:FUYA_DXGI_ADAPTER=$previousDevice}
    if($reports.Count){Export-FuyaHardwareComparison $reports}
    if($issues.Count){throw ($issues -join ' / ')}
    if($RequireNativeFrame){
        $matrixPath=Join-Path $inventory 'matrix.json'
        $options=@('-B',"$PSScriptRoot/benchmark.py",'--out',$matrixPath)
        if($ReferenceMatrix){$options+=@('--reference',$ReferenceMatrix)}
        $options+='--gpu'
        $options+=$reports
        Write-Host "Hardware baseline $matrixPath"
        & python @options
        if($LASTEXITCODE){throw "Hardware validation failed. See $matrixPath"}
    }
}

function Get-FuyaAcceptanceInputs {
    $files=@(Get-Item -LiteralPath "$root/CMakeLists.txt")
    foreach($path in 'include','src','studio','tests','player','examples','scripts','assets','.github/workflows'){
        $files+=Get-ChildItem -LiteralPath "$root/$path" -File -Recurse
    }
    foreach($entry in $files | Sort-Object FullName){
        [pscustomobject]@{path=$entry.FullName.Substring($root.Length+1)
            sha256=(Get-FileHash -LiteralPath $entry.FullName).Hash}
    }
}
function Assert-FuyaHeadlessBuild($record,[string]$exe) {
    if($record.version -ne $version -or $record.profile -ne 'headless' -or
       !$record.inputs -or $record.sha256 -ne (Get-FileHash -LiteralPath $exe).Hash -or
       (Compare-Object $record.inputs @(Get-FuyaAcceptanceInputs) -Property path,sha256 -CaseSensitive)){
        throw 'The tested HEADLESS build does not match this source tree. Run -Headless again.'
    }
}
# Opt-in sampler for a process started by this script. QPC is shared across
# processes. Neither a flat cycle count nor a state sample proves causality.
function Initialize-FuyaThreadSampler {
    if('Fuya.ThreadSampler' -as [type]){return}
    Add-Type -TypeDefinition @"
using System;
using System.IO;
using System.Diagnostics;
using System.Threading;
using System.Runtime.InteropServices;
namespace Fuya {
 public sealed class ThreadSampler : IDisposable {
    [DllImport("kernel32.dll")] static extern IntPtr OpenThread(uint access,bool inherit,int tid);
    [DllImport("kernel32.dll")] static extern uint GetProcessIdOfThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern bool QueryThreadCycleTime(IntPtr thread,out ulong cycles);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll")] static extern IntPtr CreateWaitableTimerExW(IntPtr sa,IntPtr name,uint flags,uint access);
    [DllImport("kernel32.dll")] static extern bool SetWaitableTimer(IntPtr timer,ref long due,int period,IntPtr cb,IntPtr arg,bool resume);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h,uint ms);
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
    [DllImport("kernel32.dll")] static extern UIntPtr SetThreadAffinityMask(IntPtr h,UIntPtr mask);
    [DllImport("kernel32.dll")] static extern uint GetCurrentProcessorNumber();
    readonly string path;
    readonly int pid;
    readonly Thread worker;
    volatile bool end;
    Exception fault;
    public int Tid {get;private set;}
    public long Samples {get;private set;}
    public readonly long RequestedMask;
    public long ObservedMask {get;private set;}
    public long GapsOver10Ms {get;private set;}
    public double MaxGapMs {get;private set;}
    public double MeanGapMs {get;private set;}
    public ThreadSampler(int processID,string file) : this(processID,file,0){}
    public ThreadSampler(int processID,string file,long mask){
        path=file;pid=processID;RequestedMask=mask;
        worker=new Thread(Run){IsBackground=true};
        worker.Start();
    }
    void Run(){
        IntPtr timer=IntPtr.Zero, handle=IntPtr.Zero;
        try {
            if(RequestedMask!=0&&SetThreadAffinityMask(GetCurrentThread(),(UIntPtr)unchecked((ulong)RequestedMask))==UIntPtr.Zero)
                throw new InvalidOperationException("Cannot bind observer thread");
            using(var proc=Process.GetProcessById(pid))
            using(var log=new StreamWriter(path,false,System.Text.Encoding.ASCII,65536)){
                DateTime first=DateTime.MaxValue;
                foreach(ProcessThread thread in proc.Threads){
                    DateTime start=thread.StartTime;
                    if(start<first){first=start;Tid=thread.Id;}
                }
                handle=OpenThread(0x0800,false,Tid);
                if(handle==IntPtr.Zero||GetProcessIdOfThread(handle)!=pid)throw new Exception("Cannot identify main thread");
                timer=CreateWaitableTimerExW(IntPtr.Zero,IntPtr.Zero,2,0x100002);
                log.WriteLine("tid,qpc_before,qpc_after,cycles,state,wait_reason,state_end");
                long hz=Stopwatch.Frequency, flat=0, lastProbe=0;
                ulong prior=0;
                long lastSample=0;
                while(!end){
                    long tick=Stopwatch.GetTimestamp();
                    ulong cycles;
                    if(!QueryThreadCycleTime(handle,out cycles))throw new Exception("Thread clock unavailable");
                    long sampled=Stopwatch.GetTimestamp();
                    if(RequestedMask!=0){
                        long bit=1L<<(int)GetCurrentProcessorNumber();
                        if((RequestedMask&bit)==0)throw new InvalidOperationException("Observer left its CPU mask");
                        ObservedMask|=bit;
                    }
                    string state="", reason="";
                    long stateEnd=0;
                    if(cycles!=prior){flat=sampled;prior=cycles;}
                    // Only inspect state on stalls. Skip continuous GPU/device
                    // waits after one probe and bound observer CPU usage.
                    if(flat!=0 && sampled-flat>=hz/250 && sampled-lastProbe>=hz/40 && lastProbe<flat){
                        lastProbe=sampled;
                        proc.Refresh();
                        if(proc.HasExited)break;
                        foreach(ProcessThread thread in proc.Threads)if(thread.Id==Tid){
                            var value=thread.ThreadState;
                            state=value.ToString();
                            if(value==System.Diagnostics.ThreadState.Wait)reason=thread.WaitReason.ToString();
                            break;
                        }
                        stateEnd=Stopwatch.GetTimestamp();
                    }
                    // Measure the unsampled interval. OS delays and the cost of
                    // probing ThreadState both contribute to this blind spot.
                    // A probe may see process exit and abandon this last
                    // row. Count only gaps represented in the CSV below.
                    if(lastSample!=0){
                        double gap=1000.0*(tick-lastSample)/hz;
                        if(gap>10)GapsOver10Ms++;
                        MaxGapMs=Math.Max(MaxGapMs,gap);
                        MeanGapMs+=(gap-MeanGapMs)/Samples;
                    }
                    lastSample=sampled;
                    log.WriteLine(Tid+","+tick+","+sampled+","+cycles+","+state+","+reason+","+stateEnd);
                    Samples++;
                    long due=-20000;
                    if(timer==IntPtr.Zero||!SetWaitableTimer(timer,ref due,0,IntPtr.Zero,IntPtr.Zero,false))Thread.Sleep(2);
                    else if(WaitForSingleObject(timer,2000)!=0)throw new Exception("Sampler watchdog");
                }
            }
        } catch(Exception ex){fault=ex;}
        finally{if(timer!=IntPtr.Zero)CloseHandle(timer);if(handle!=IntPtr.Zero)CloseHandle(handle);}
    }
    public void Dispose(){
        end=true;
        worker.Join();
        if(fault!=null)throw new Exception("Thread sampler failed: "+fault.Message,fault);
        if(Samples==0)throw new Exception("No thread samples");
    }
 }
}
"@
}

function Test-FuyaStallTrace([string]$data,[long]$expected) {
    # Single streaming join on capture order. Keep just one frame and one event
    # live even during a multi-hour soak. Both files contain only numeric data.
    $frames=[IO.File]::OpenText("$data/frames.csv")
    try {
        $events=[IO.File]::OpenText("$data/stalls.csv")
        try {
            $cols=$frames.ReadLine().Split(',')
            $fields=$events.ReadLine().Split(',')
            $map=foreach($name in 'frame','wall_ms','update_ms','physics_ms','begin_ms','record_ms','present_ms','fence_ms','reload'){
                $a=[array]::IndexOf($cols,$name)
                $b=[array]::IndexOf($fields,$name)
                if($a -lt 0 -or $b -lt 0){return $false}
                [pscustomobject]@{frame=$a;event=$b}
            }
            $seen=0
            while($null -ne ($line=$frames.ReadLine())){
                $head=$line.Split([char]',',7)
                if($head.Count -lt 7){return $false}
                if($head[0] -eq '1' -or [double]$head[5] -le 50){continue}
                $event=$events.ReadLine()
                if(!$event){return $false}
                $left=$line.Split(',')
                $right=$event.Split(',')
                if($right.Count -ne $fields.Count -or $left.Count -ne $cols.Count){return $false}
                foreach($pair in $map){
                    if($left[$pair.frame] -cne $right[$pair.event]){return $false}
                }
                $seen++
            }
            return ($seen -eq $expected -and $null -eq $events.ReadLine())
        } finally {$events.Dispose()}
    } finally {$frames.Dispose()}
}
function Invoke-FuyaRuntimeStress {
    $started=[DateTime]::UtcNow
    $dir=Join-Path $work ('runtime/'+$version+'-'+$started.ToString('yyyyMMdd-HHmmss-fff'))
    [void][IO.Directory]::CreateDirectory($dir)
    $producer=Join-Path $build 'Release/FuyaEngine.exe'
    $player=Join-Path $build 'Release/FuyaPlayer.exe'
    $binaries=Get-FileHash -LiteralPath $producer,$player
    Write-Host "Runtime archive $dir"
    # Keep the player and its input isolated from previous CTest exports.
    $task=Start-Process -FilePath $producer -WindowStyle Hidden -WorkingDirectory $dir -PassThru -ArgumentList '--gallery-create'
    if(!$task.WaitForExit(240000)){$task.Kill();throw "Gallery export timed out $dir"}
    $app=Join-Path $dir '.codex/qa/gallery/solo/Court.exe'
    if($task.ExitCode -or !(Test-Path -LiteralPath $app)){
        throw "Court export failed. Check FUYA_GALLERY assets and $dir/.codex/qa/studio-error.txt"
    }
    $hash=(Get-FileHash -LiteralPath $app).Hash
    $oldEtw=$env:FUYA_ETW
    $oldAdaptive=$env:FUYA_ADAPTIVE
    if($TraceSystem){& "$PSScriptRoot/trace.ps1" -Probe -RequireSystem | Out-Host}
    $oldBodies=$env:FUYA_STRESS_BODIES
    $oldNative=$env:FUYA_NATIVE
    $child=$null;$sampler=$null
    try{
        $env:FUYA_ADAPTIVE=if($Adaptive){"1"}else{"0"}
        $env:FUYA_STRESS_BODIES="$RuntimeBodies"
        if($TraceEtw){$env:FUYA_ETW='2'}
        if($RequireNative){$env:FUYA_NATIVE='strict'}
        $child=Start-Process -FilePath $app -PassThru -WindowStyle Hidden -WorkingDirectory $dir `
            -ArgumentList @('--stress-runtime',"$RuntimeSeconds") -RedirectStandardOutput "$dir/run.log" -RedirectStandardError "$dir/error.log"
        if($TraceSteps){$sampler=[Fuya.ThreadSampler]::new($child.Id,"$dir/scheduler.csv")}
        if($TraceSystem){
            & "$PSScriptRoot/trace.ps1" -Runtime "$dir/.codex/qa/runtime" -ProcessId $child.Id -Seconds $RuntimeSeconds -RequireSystem | Out-Host
        }
        if(!$child.WaitForExit(1000*($RuntimeSeconds+240))){throw "Runtime watchdog timeout $dir"}
        $child.WaitForExit()
        $status=$child.ExitCode
    }finally{
        $env:FUYA_ADAPTIVE=$oldAdaptive
        $env:FUYA_ETW=$oldEtw
        $env:FUYA_STRESS_BODIES=$oldBodies
        $env:FUYA_NATIVE=$oldNative
        if($child -and !$child.HasExited){$child.Kill();$child.WaitForExit()}
        if($sampler){$sampler.Dispose()}
    }
    if($status){Get-Content "$dir/error.log";throw "Runtime stress failed ($status) $dir"}
    $data=Join-Path $dir '.codex/qa/runtime'
    $s=Import-Csv -LiteralPath "$data/summary.csv"
    $check=Get-FileHash -LiteralPath $producer,$player
    if((Compare-Object $check $binaries -Property Path,Hash) -or $hash -ne (Get-FileHash -LiteralPath $app).Hash -or
       (Compare-Object $runtimeInputs @(Get-FuyaAcceptanceInputs) -Property path,sha256 -CaseSensitive)){
        throw 'Build or source changed during the runtime test'
    }
    if($TraceEtw -or $TraceSystem){
        & "$PSScriptRoot/trace.ps1" -Runtime $data -RequireFrames:$TraceEtw -RequireSystem:$TraceSystem | Out-Host
        $etwInfo=Get-Content "$data/trace-summary.json" -Raw|ConvertFrom-Json
        if($TraceEtw -and (!$etwInfo.apiEnabled -or !$etwInfo.metrics.executePairs -or !$etwInfo.metrics.presentPairs)){
            throw 'Application ETW lacks D3D12 or DXGI API pairs'
        }
    }
    $steps=if($RuntimeBodies){[long]$s.ticks}else{0}
    $native=([int]$s.backend -eq 12 -and [long]$s.native_frames -eq [long]$s.frames -and
        [long]$s.temporary_textures -eq 0 -and ([long]$s.field_copies+[long]$s.field_reuse) -ge [long]$s.frames)
    $memory=Import-Csv "$data/memory.csv"
    $tags=@($memory.tag|Sort-Object -Unique)
    $samples=@($memory|Where-Object tag -eq 'lua')
    # Compare ten equal sample groups. Skip the first for cache warmup.
    # Process commit includes drivers and allocators. A sustained trend
    # warrants investigation even if the tracked subset did not grow.
    $window=[int][Math]::Floor($samples.Count/10)
    $medians=@()
    if($window -ge 1){
        foreach($i in 1..9){
            $lo=if($i -eq 9){$samples.Count-$window}else{$i*$window}
            $v=@($samples[$lo..($lo+$window-1)]|ForEach-Object {[long]$_.private_bytes}|Sort-Object)
            $medians+=($v[[int][Math]::Floor(($window-1)/2)]+$v[[int][Math]::Floor($window/2)])/2.0
        }
    }
    $rises=0
    for($i=1;$i -lt $medians.Count;$i++){if($medians[$i] -gt $medians[$i-1]){$rises++}}
    $drift=if($medians.Count){($medians[-1]-$medians[0])/1MB}else{0}
    $growth=($RuntimeSeconds -ge 1800 -and $drift -gt 16 -and $rises -ge 7)
    $stable=([double]$s.mean_fps -ge 60 -and [double]$s.p99_ms -gt 0 -and [double]$s.p99_ms -le (1000./60) -and
        [double]$s.low_fps -ge 60 -and [int]$s.bursts_60 -eq 0 -and [double]$s.dropped_ms -eq 0)
    Write-Host "Mean $($s.mean_fps) fps, P99 $($s.p99_ms) ms, 1% low $($s.low_fps) fps, bursts $($s.bursts_60), stable 60: $stable"
    Write-Host "Private commit drift $drift MiB, rising intervals $rises / 8"
    $expected=if($TraceAllocations){8}else{1}
    $accounted=([int]$s.cpp_audit -eq [int]$TraceAllocations.IsPresent -and
        $tags.Count -eq $expected -and $tags -contains 'lua' -and
        $samples.Count -ge [int]($RuntimeSeconds*.5) -and $samples.Count*$expected -eq $memory.Count -and
        [long]$samples[-1].allocations -gt 0 -and [long]$samples[-1].private_bytes -gt 0 -and
        !($memory|Where-Object {[long]$_.failures -gt 0 -or [int]$_.cpp_audit -ne [int]$TraceAllocations.IsPresent}|Select-Object -First 1) -and
        (!$TraceAllocations -or ($memory|Where-Object { $_.tag -eq 'graphics' -and [long]$_.allocations -gt 0 }|Select-Object -First 1)))
    $pinned=$null -eq $env:FUYA_DXGI_ADAPTER -or [long]$s.adapter_index -eq [int]$env:FUYA_DXGI_ADAPTER
    $direct=[long]$s.native_output -eq [long]$s.frames -and [long]$s.native_timing -eq [long]$s.frames
    $traceMatches=Test-FuyaStallTrace $data ([long]$s.over50)
    $allNative=([long]$s.active_native_only -eq [long]$s.active_frames -and
        [long]$s.hud_frames -eq [long]$s.active_frames -and [long]$s.segmented_frames -eq [long]$s.active_frames -and
        [long]$s.active_bridge_flushes -eq 0 -and [long]$s.copy_bytes -gt 0 -and [long]$s.copy_batches -gt 0)
    $valid=([int]$s.adaptive -eq [int]$Adaptive.IsPresent -and $traceMatches -and (!$RequireNativeFrame -or $allNative) -and $accounted -and $pinned -and (!$RequireNativeOutput -or $direct) -and (!$RequireNative -or $native) -and [double]$s.seconds -ge $RuntimeSeconds -and [int]$s.frames -gt 0 -and
        [long]$s.physics_steps -eq $steps -and [long]$s.lua_calls -eq [long]$s.ticks -and
        [long]$s.rp_steps -gt 0 -and [long]$s.reloads -gt 0 -and [long]$s.async_assets -gt 0 -and
        [long]$s.gpu_valid -gt 0 -and [int]$s.software -eq 0 -and
        (!$TraceSteps -or $sampler.Tid -eq [int]$s.thread_id))
    $files=foreach($name in 'frames','gpu','physics','memory','stalls','summary'){Get-FileHash -LiteralPath "$data/$name.csv"}
    if($TraceSteps){$files+=Get-FileHash -LiteralPath "$dir/scheduler.csv"}
    if($TraceEtw -or $TraceSystem){$files+=Get-FileHash -LiteralPath "$data/trace-summary.json"}
    if($TraceEtw){$files+=Get-FileHash -LiteralPath "$data/fuya.etl","$data/etw-status.json"}
    $runtimeInputs|Export-Csv -LiteralPath "$dir/inputs.csv" -Encoding UTF8 -NoTypeInformation
    [pscustomobject]@{version=$version;started=$started.ToString('o');requested=$RuntimeSeconds;
        bodies=$RuntimeBodies;sampled=$TraceSteps.IsPresent;summary=$s;files=$files;executables=$check;
        stable60=$stable;requireStable60=$RequireStable60.IsPresent;privateDriftMiB=$drift;risingIntervals=$rises;sustainedGrowth=$growth;
        requireNativeFrame=$RequireNativeFrame.IsPresent;nativeFrameCoverage=$allNative;game=$hash;allocationAudit=$TraceAllocations.IsPresent;requireNative=$RequireNative.IsPresent;nativeCoverage=$native;coverage=$valid} | ConvertTo-Json -Depth 5 | Set-Content "$dir/results.json" -Encoding UTF8
    if($RequireNativeFrame){
        & python -B "$PSScriptRoot/benchmark.py" --frames $data --out "$dir/waits.json" | Write-Host
        if($LASTEXITCODE){throw "Frame counter or timeline validation failed $dir"}
    }
    $report=Write-FuyaHardwareSnapshot $s $dir $hash ($valid -and !$growth) $stable $drift
    if(!$valid){throw "Incomplete hardware runtime coverage $dir"}
    if($growth){throw "Sustained private memory growth $dir"}
    if($RequireStable60 -and !$stable){throw "60 Hz budget failed $dir"}
    Write-Host "Verified coverage: $($s.frames) frames, $($s.ticks) game ticks, $($s.reloads) imports"
    if($report){return $report}
}

# Run the exact archived Release binary under controlled, process-local
# contention. No changes to the system scheduler, power policy or priorities.
function Invoke-FuyaPressureTrial([string]$exe,[string]$qa,[int]$seconds,[long]$mask,[int]$load) {
    if(!('Fuya.CpuLoad40' -as [type])){
        Add-Type -TypeDefinition @"
using System;
using System.Threading;
using System.Runtime.InteropServices;
namespace Fuya {
    public sealed class CpuLoad40 : IDisposable {
        [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
        [DllImport("kernel32.dll")] static extern UIntPtr SetThreadAffinityMask(IntPtr h,UIntPtr affinity);
        [DllImport("kernel32.dll")] static extern bool GetSystemTimes(out ulong idle,out ulong kernel,out ulong user);
        public static ulong[] SampleSystem() {
            ulong i,k,u;
            if(!GetSystemTimes(out i,out k,out u))throw new InvalidOperationException("Cannot read CPU utilization");
            return new ulong[]{i,k+u};
        }
        readonly Thread[] workers;
        [DllImport("kernel32.dll")] static extern uint GetCurrentProcessorNumber();
        readonly CountdownEvent ready,rebound;
        volatile bool restore;
        readonly long[] observed;
        public long[] ObservedMasks {get{return (long[])observed.Clone();}}
        public void Rebind(){
            // Expanding process affinity can reset thread affinity. Each
            // worker confirms its original single-processor assignment.
            restore=true;
            if(!rebound.Wait(5000)||failed!=0)throw new InvalidOperationException("Cannot restore load placement");
        }
        public bool PlacementValid {get{return failed==0;}}
        readonly long[] counts;
        volatile bool stop;
        int failed;
        public const int BlocksPerSecond=8000;
        public long[] Counts {get{return (long[])counts.Clone();}}
        public CpuLoad40(long mask,int count) {
            workers=new Thread[count];
            counts=new long[count];
            observed=new long[count];
            ready=new CountdownEvent(count);
            rebound=new CountdownEvent(count);
            try {
                for(int i=0;i<count;i++) {
                    long bit=mask & -mask;
                    if(bit==0)throw new ArgumentException("Load exceeds CPU mask");
                    mask-=bit;
                    int n=i;
                    workers[i]=new Thread(delegate() {
                        if(SetThreadAffinityMask(GetCurrentThread(),(UIntPtr)(ulong)bit)==UIntPtr.Zero){
                            Interlocked.Increment(ref failed);ready.Signal();return;
                        }
                        ready.Signal();
                        bool pinned=false;
                        long work=0;
                        ulong v=(ulong)(n+5);
                        // Release a fixed batch every 20 ms. Late batches are
                        // caught up, never silently dropped or scaled by CPU speed.
                        var clock=System.Diagnostics.Stopwatch.StartNew();
                        while(!stop) {
                            if(!pinned&&restore){
                                if(SetThreadAffinityMask(GetCurrentThread(),(UIntPtr)(ulong)bit)==UIntPtr.Zero){
                                    Interlocked.Increment(ref failed);rebound.Signal();return;
                                }
                                pinned=true;
                                rebound.Signal();
                            }
                            long due=(clock.ElapsedMilliseconds/20+1)*(BlocksPerSecond/50);
                            if(work>=due){Thread.Sleep(1);continue;}
                            if(pinned&&(work&31)==0){
                                long actual=1L<<(int)GetCurrentProcessorNumber();
                                observed[n]|=actual;
                                if(actual!=bit){Interlocked.Increment(ref failed);return;}
                            }
                            for(int j=0;j<8192;j++){
                                v=unchecked(v*6364136223846793005UL+1UL);
                                v^=v>>25;
                            }
                            work++;
                            if((work&31)==0)Interlocked.Exchange(ref counts[n],work);
                        }
                        counts[n]=work;
                        GC.KeepAlive(v);
                    });
                    workers[i].IsBackground=true;
                    workers[i].Start();
                }
                if(!ready.Wait(5000)||failed!=0)throw new InvalidOperationException("Cannot establish CPU load");
            } catch {Dispose();throw;}
        }
        public void Dispose(){
            stop=true;
            foreach(var w in workers)if(w!=null&&w.IsAlive)w.Join();
            ready.Dispose();rebound.Dispose();
        }
    }
}
"@
    }
    $hostProcess=[Diagnostics.Process]::GetCurrentProcess()
    $oldMask=$hostProcess.ProcessorAffinity
    if($mask -le 0 -or ($mask -band $oldMask.ToInt64()) -ne $mask){throw "CPU mask is unavailable"}
    $bits=[Convert]::ToString($mask,2).Replace('0','').Length
    if($load -lt 0 -or $load -ge $bits){throw 'Reserve at least one logical CPU for simulation'}
    [void][IO.Directory]::CreateDirectory($qa)
    $app=Join-Path $qa 'project_tests.exe'
    $expected=(Get-FileHash -LiteralPath $exe).Hash
    Copy-Item -LiteralPath $exe -Destination $app
    if((Get-FileHash -LiteralPath $app).Hash -ne $expected){throw 'Snapshot mismatch'}
    $observerMask=$oldMask.ToInt64() -band (-bnot $mask)
    $placement=if($observerMask){'disjoint'}else{'shared'}
    if(!$observerMask){$observerMask=$mask}
    $loadSession=$null;$child=$null;$sampler=$null
    $observer=$null
    try {
        $hostProcess.ProcessorAffinity=[IntPtr]$mask
        $loadSession=[Fuya.CpuLoad40]::new($mask,$load)
        Start-Sleep -Milliseconds 600
        $started=[datetime]::UtcNow
        $hostProcess.Refresh();$cpu0=$hostProcess.TotalProcessorTime.TotalSeconds
        $prior=$loadSession.Counts
        $previous=[Fuya.CpuLoad40]::SampleSystem()
        $samples=[Collections.Generic.List[object]]::new()
        $timer=[Diagnostics.Stopwatch]::StartNew()
        $child=Start-Process -FilePath $app -ArgumentList @('--stability',"$seconds") -PassThru -WindowStyle Hidden -WorkingDirectory $qa -RedirectStandardOutput "$qa/run.log" -RedirectStandardError "$qa/error.log"
        if($child.ProcessorAffinity.ToInt64() -ne $mask){throw 'Child affinity not inherited'}
        # Only the child keeps the constrained mask. The observer can then
        # run independently, even when every solver CPU is saturated.
        $hostProcess.ProcessorAffinity=$oldMask
        $loadSession.Rebind()
        if($TraceSteps){$sampler=[Fuya.ThreadSampler]::new($child.Id,"$qa/scheduler.csv",$observerMask)}
        # Sample the machine as a whole without inspecting other applications
        # or making the solver thread perform instrumentation or file I/O.
        do {
            $exited=$child.WaitForExit(5000)
            $sample=[Fuya.CpuLoad40]::SampleSystem()
            $total=$sample[1]-$previous[1]
            if($total -gt 0){
                $samples.Add([pscustomobject]@{seconds=$timer.Elapsed.TotalSeconds
                  idle=$sample[0]-$previous[0];total=$total})
                $previous=$sample
            }
            if(!$exited -and $timer.Elapsed.TotalSeconds -gt $seconds+180){throw 'Physics watchdog timeout'}
        }while(!$exited)
        $child.WaitForExit()
        $timer.Stop()
        $hostProcess.Refresh()
        $used=$hostProcess.TotalProcessorTime.TotalSeconds-$cpu0
        $done=$loadSession.Counts
        $status=$child.ExitCode
    }finally{
        try{
            if($loadSession){
                $loadSession.Dispose()
                $loadMasks=$loadSession.ObservedMasks
            }
        }finally{
            # Restoring the process mask can reset individual thread masks.
            # Join the observer first so its last sample cannot leave its CPUs.
            try{
                try{if($child -and !$child.HasExited){$child.Kill();$child.WaitForExit()}}
                finally{if($sampler){$sampler.Dispose()}}
            }finally{$hostProcess.ProcessorAffinity=$oldMask}
        }
    }
    Get-Content "$qa/run.log" | Write-Host
    if(!(Test-Path "$qa/stability.csv")){Get-Content "$qa/error.log";throw "Missing trace $qa"}
    $s=Import-Csv "$qa/stability.csv"
    $detail=Get-Content "$qa/error.log" -Raw
    $valid=[double]$s.seconds -ge $seconds -and [long]$s.ticks -eq 24*[long]$s.cycles -and
           [long]$s.invalid_reloads -eq [long]$s.cycles -and [long]$s.rejected_assets -eq [long]$s.cycles -and
           [long]$s.private_delta -le 8388608 -and [long]$s.handle_delta -le 4 -and
           ($status -eq 0 -or ($status -eq 1 -and $detail -match 'sustained physics latency threshold'))
    $samples | Export-Csv -NoTypeInformation -LiteralPath "$qa/system.csv" -Encoding UTF8
    $files=foreach($f in 'steps.csv','cycles.csv','stability.csv','system.csv'){Get-FileHash -LiteralPath "$qa/$f"}
    if($TraceSteps){
        $observer=[pscustomobject]@{placement=$placement;requestedMask=$observerMask;observedMask=$sampler.ObservedMask
            samples=$sampler.Samples;meanGapMs=$sampler.MeanGapMs;maxGapMs=$sampler.MaxGapMs;gapsOver10Ms=$sampler.GapsOver10Ms}
        $valid=$valid -and $sampler.Samples -gt 1 -and $sampler.ObservedMask -ne 0
        $first=Get-Content "$qa/phases.csv" -TotalCount 2|ConvertFrom-Csv
        if(!$first -or [int]$first.tid -ne $sampler.Tid){throw "Thread ID mismatch $qa"}
        $files+=Get-FileHash -LiteralPath "$qa/phases.csv","$qa/scheduler.csv"
    }
    $cpu=$used/$timer.Elapsed.TotalSeconds
    $rates=@(for($i=0;$i -lt $load;$i++){($done[$i]-$prior[$i])/$timer.Elapsed.TotalSeconds})
    $valid=$valid -and $loadSession.PlacementValid -and !@($loadMasks|Where-Object {$_ -eq 0}).Count
    $valid=$valid -and (!$load -or ($cpu -gt 0 -and !@($rates|Where-Object {[Math]::Abs($_/[Fuya.CpuLoad40]::BlocksPerSecond-1) -gt .025}).Count))
    $info=[pscustomobject]@{started=$started.ToString('o');requested=$seconds;exe=$expected;cpuMask=$mask;logicalCPUs=$bits;loadThreads=$load
       observer=$observer;loadObservedMasks=$loadMasks
       loadCoreSeconds=$used;averageCpuLoad=$cpu;workPerSecond=$rates;targetPerSecond=[Fuya.CpuLoad40]::BlocksPerSecond;elapsed=$timer.Elapsed.TotalSeconds;exitCode=$status
       summary=$s;files=$files;valid=$valid;passed=($valid -and $status -eq 0);path=$qa}
    $info | ConvertTo-Json -Depth 6|Set-Content "$qa/trial.json" -Encoding UTF8
    if(!$valid){throw "Invalid workload or correctness failure $qa"}
    return $info
}

function Invoke-FuyaCpuBudget {
    $dir=Join-Path $work ('cpu/'+$version+'-'+[datetime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
    [void][IO.Directory]::CreateDirectory($dir)
    $current=Join-Path $work 'build-headless/Release/project_tests.exe'
    $record=Get-Content -LiteralPath "$work/build-headless/tested.json" -Raw -Encoding UTF8|ConvertFrom-Json
    Assert-FuyaHeadlessBuild $record $current
    $record | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$dir/tested.json" -Encoding UTF8
    $ref=$null
    if($BaselineTest){
        $ref=(Get-Item -LiteralPath $BaselineTest).FullName
        if((Get-FileHash -LiteralPath $current).Hash -eq (Get-FileHash -LiteralPath $ref).Hash){throw 'Baseline equals current test'}
    }
    $programs=@{A=$ref;B=$current}
    $tags=if($ref){'ABBA'}else{'B'}
    $hash=@{}
    foreach($tag in 'A','B'){
        if(!$programs[$tag]){continue}
        $hash[$tag]=(Get-FileHash -LiteralPath $programs[$tag]).Hash
    }
    if($hash.B -ne $record.sha256){throw 'Test binary replaced before comparison'}
    $trials=@()
    $sequence=0
    Write-Host "CPU budget archive $dir"
    foreach($tag in $tags.ToCharArray()){
        $key="$tag"
        $trialPath=Join-Path $dir ("{0:D2}-{1}" -f (++$sequence),$key)
        $trial=Invoke-FuyaPressureTrial $programs[$key] $trialPath $TrialSeconds $CpuMask $LoadThreads
        if($trial.exe -ne $hash[$key]){throw 'Test program changed during comparison'}
        $trials+=$trial
    }
    # Reject differing contacts, islands, events, solver iteration counts
    # or residuals on the common prefix. Timing and scheduling are excluded.
    $common=[long](($trials|ForEach-Object {[long]$_.summary.ticks}|Measure-Object -Minimum).Minimum)
    $streams=@()
    try{
        foreach($trial in $trials){
            $reader=[IO.File]::OpenText((Join-Path $trial.path 'steps.csv'))
            $streams+=$reader
            if(!$reader.ReadLine().StartsWith('step,step_ms,contacts,islands,iterations,events,workers,batches,penetration_m,residual_mps')){throw 'Unexpected trace schema'}
        }
        if($ref){
            for($i=1;$i -le $common;$i++){
                $first=$null
                foreach($reader in $streams){
                    $line=$reader.ReadLine()
                    if(!$line){throw "Short trace at $i"}
                    $fields=$line.Split(',')
                    $sample=$fields[0,2,3,4,5,8,9] -join ','
                    if(!$first){$first=$sample}
                    if($fields.Count -lt 10 -or [long]$fields[0] -ne $i -or $first -cne $sample){throw "Physics mismatch at $i"}
                }
            }
        }
    }finally{foreach($stream in $streams){$stream.Dispose()}}
    $candidate=@($trials | Where-Object exe -eq $hash.B)
    $ok=($candidate.Count -gt 0 -and !@($candidate | Where-Object {!$_.passed}).Count)
    $comparison=$null
    if($ref){
        $before=@($trials | Where-Object exe -eq $hash.A)
        $meanP99={param($series)($series|ForEach-Object {[double]$_.summary.p99_ms}|Measure-Object -Average).Average}
        $burst={param($series)($series|ForEach-Object {[int]$_.summary.burst}|Measure-Object -Maximum).Maximum}
        $comparison=[ordered]@{beforeP99=(& $meanP99 $before);afterP99=(& $meanP99 $candidate)
                                beforeBurst=(& $burst $before);afterBurst=(& $burst $candidate)}
        if($comparison.afterP99 -gt [Math]::Max(8.333333,$comparison.beforeP99*1.05) -or
           $comparison.afterBurst -gt [Math]::Max(2,[int]$comparison.beforeBurst)){$ok=$false}
    }
    $trialSummary=[ordered]@{version=$version;sequence=$tags;commonSteps=$common;cpuMask=$CpuMask;workers=$LoadThreads
        programs=$hash;comparison=$comparison;trials=$trials;passed=$ok}
    $trialSummary|ConvertTo-Json -Depth 9|Set-Content "$dir/comparison.json" -Encoding UTF8
    if($BudgetSoakSeconds){
        $long=Invoke-FuyaPressureTrial $current "$dir/soak" $BudgetSoakSeconds $CpuMask $LoadThreads
        if($long.exe -ne $hash.B){throw 'Soak binary differs from comparison'}
        $ok=$ok -and $long.passed
        $trialSummary['soak']=$long
    }
    Assert-FuyaHeadlessBuild $record $current
    $trialSummary['passed']=$ok
    $trialSummary|ConvertTo-Json -Depth 9|Set-Content "$dir/results.json" -Encoding UTF8
    if(!$ok){throw "CPU budget failed $dir"}
    Write-Host "CPU budget passed $dir"
}
if($CpuBudget -and ($CoreOnly -or $PlayerOnly -or $MemoryCheck -or $Acceptance -or $SkipTests -or $Headless)){
    throw 'CPU budget uses an existing HEADLESS build'
}
if(!$CpuBudget -and ($BaselineTest -or $BudgetSoakSeconds -or $PSBoundParameters.ContainsKey('CpuMask') -or
   $PSBoundParameters.ContainsKey('TrialSeconds') -or $PSBoundParameters.ContainsKey('LoadThreads'))){throw 'Specify -CpuBudget'}
if($BudgetSoakSeconds -and $BudgetSoakSeconds -lt 60){throw 'A budget soak requires 60 seconds or more'}
$oldCache=$env:FUYA_CACHE_DIR
$oldTrace=$env:FUYA_TRACE_STEPS
try{
if($TraceSteps){
    $env:FUYA_TRACE_STEPS='1'
    if(!$Headless){Initialize-FuyaThreadSampler}
}
if($RuntimeSeconds){$runtimeInputs=@(Get-FuyaAcceptanceInputs)}
$env:FUYA_CACHE_DIR=Join-Path $work 'phase37/runtime-cache'
[void][IO.Directory]::CreateDirectory($env:FUYA_CACHE_DIR)
if($CpuBudget){Invoke-FuyaCpuBudget;return}
if($Acceptance){
    $inputsBefore=@(Get-FuyaAcceptanceInputs)
    $started=[DateTime]::UtcNow
    $reports=Join-Path $work 'acceptance'
    [void][IO.Directory]::CreateDirectory($reports)
    & $PSCommandPath -CoreOnly
    & $PSCommandPath -Headless
    & $PSCommandPath -PlayerOnly
    & $PSCommandPath
    & (Join-Path $PSScriptRoot 'smoke.ps1') -Scenes terrain -ShippingPlayer (Join-Path $work "player-$version/FuyaPlayer.exe")
    # Keep the checked binaries and test counts attributable even when the
    # independent performance gate fails. Re-throw after writing the archive.
    $perfError=$null
    if($Performance){
        try { & (Join-Path $PSScriptRoot 'smoke.ps1') -Scenes performance -ReferenceCourt $ReferenceCourt -Pairs $Pairs -SoakSeconds $SoakSeconds -GpuTier $GpuTier }
        catch { $perfError=$_ }
    }
    $results=foreach($name in 'core','headless','full'){
        $path=Join-Path $reports "$name.xml"
        if((Get-Item -LiteralPath $path).LastWriteTimeUtc -lt $started){throw "Stale results: $name"}
        [xml]$suite=Get-Content -LiteralPath $path -Raw -Encoding UTF8
        [pscustomobject]@{profile=$name;tests=[int]$suite.testsuite.tests;failures=[int]$suite.testsuite.failures}
    }
    $inputsAfter=@(Get-FuyaAcceptanceInputs)
    if(Compare-Object $inputsBefore $inputsAfter -Property path,sha256){
        throw 'Engine inputs changed during acceptance. Rebuild affected targets before retrying.'
    }
    $history=Join-Path $reports "$version-$($started.ToString('yyyyMMdd-HHmmss'))"
    [void][IO.Directory]::CreateDirectory($history)
    foreach($profile in 'core','headless','player','full'){
        $folder=if($profile -eq 'full'){'build'}else{"build-$profile"}
        foreach($file in 'includes','targets'){
            $item=Get-Item -LiteralPath "$work/$folder/.codex/qa/modules/$file.csv"
            if(!$item.Length){throw "Missing module graph $profile $file"}
            Copy-Item -LiteralPath $item.FullName -Destination "$history/$profile-$file.csv"
        }
    }
    $symbols=foreach($pair in 'build/FuyaEngine','build/FuyaPlayer','build-player/FuyaPlayer'){
        $mode,$name=$pair -split '/'
        $origin="$work/$mode/Release/$name"
        $proof=Get-FileHash -LiteralPath "$origin.exe"
        $pdb=Get-Item -LiteralPath "$origin.pdb"
        $saved=Join-Path $history "$mode-$name.pdb"
        Copy-Item -LiteralPath $pdb.FullName -Destination $saved
        # Use exactly the two PE fields written by the unhandled-exception
        # filter. Archive matching optimized binaries as well as private PDBs.
        $pe=[IO.File]::ReadAllBytes($proof.Path)
        $offset=[BitConverter]::ToInt32($pe,60)
        if([BitConverter]::ToUInt32($pe,$offset) -ne 0x4550){throw "Invalid PE $pair"}
        $stamp='0x{0:X8}' -f [BitConverter]::ToUInt32($pe,($offset+8))
        $image='0x{0:X8}' -f [BitConverter]::ToUInt32($pe,($offset+80))
        $exeFile="$mode-$name.exe"
        Copy-Item -LiteralPath $proof.Path -Destination "$history/$exeFile"
        if((Get-FileHash -LiteralPath "$history/$exeFile").Hash -ne $proof.Hash){throw "Changed export $pair"}
        [pscustomobject]@{app=$pair;engine=$version;host_stamp=$stamp;host_bytes=$image;binary=$proof.Hash;exe=$exeFile
            symbols=(Get-FileHash -LiteralPath $saved).Hash;file=(Split-Path $saved -Leaf)}
    }
    $symbols|ConvertTo-Json -Depth 3|Set-Content "$history/symbols.json" -Encoding UTF8
    $inputsBefore | Export-Csv -LiteralPath "$history/inputs.csv" -NoTypeInformation -Encoding UTF8
    [xml]$fullRun=Get-Content "$reports/full.xml" -Raw -Encoding UTF8
    if('gallery_residency' -in $fullRun.testsuite.testcase.name){
        $graphic=Get-Item -LiteralPath "$work/build/.codex/qa/gallery/solo/.codex/qa/residency.csv"
        if($graphic.LastWriteTimeUtc -lt $started){throw "Stale graphics residency archive"}
        $samples=@(Import-Csv -LiteralPath $graphic.FullName)
        if($samples.Count -ne 6 -or @($samples|Where-Object {
            [int]$_.sprite_count -ne 1 -or [int]$_.sprite_bytes -ne 4
        }).Count){throw 'Unexpected sprite residency after re-upload'}
        Copy-Item -LiteralPath $graphic.FullName -Destination "$history/residency.csv"
        $runtime=Join-Path $graphic.DirectoryName 'runtime'
        foreach($name in 'summary','frames','gpu','physics'){
            $row=Get-Item -LiteralPath "$runtime/$name.csv"
            if($row.LastWriteTimeUtc -lt $started -or !$row.Length){throw "Missing runtime record $name"}
            Copy-Item -LiteralPath $row.FullName -Destination "$history/runtime-$name.csv"
        }
        $sum=Import-Csv "$history/runtime-summary.csv"
        $frames=@(Import-Csv "$history/runtime-frames.csv")
        $switches=@($frames | Where-Object { [int]$_.reload -eq 1 })
        if([double]$sum.seconds -lt 20 -or [long]$sum.ticks -lt 1 -or [long]$sum.rp_steps -lt 1 -or
            [long]$sum.ticks -ne [long]$sum.lua_calls -or [long]$sum.physics_steps -ne [long]$sum.ticks -or
            [int]$sum.frames -ne $frames.Count -or $switches.Count -lt 1 -or [long]$sum.async_assets -lt 1 -or
            [int]$sum.reloads -ne $switches.Count -or [int]$sum.gpu_valid -lt 1 -or
            @($switches | Where-Object { [int]$_.model_uploads -or [int]$_.texture_uploads -or
                ![int]$_.texture_hits -or ![int]$_.model_hits }).Count){
            throw 'Runtime workload missed a subsystem or reuploaded an unchanged embedded asset'
        }
    }
    foreach($name in 'core','headless','full'){Copy-Item -LiteralPath (Join-Path $reports "$name.xml") -Destination $history}
    foreach($profile in 'headless','full'){
        $dir=if($profile -eq 'full'){'build'}else{'build-headless'}
        $qa=Join-Path $work "$dir/.codex/qa/physics"
        foreach($name in 'cycles.csv','steps.csv','stability.csv'){
            $artifact=Get-Item -LiteralPath (Join-Path $work "$dir/.codex/qa/stability/$name")
            if($artifact.LastWriteTimeUtc -lt $started -or !$artifact.Length){throw "Stale stability archive $profile $name"}
            Copy-Item -LiteralPath $artifact.FullName -Destination (Join-Path $history "$profile-$name")
        }
        foreach($name in 'trace.bin','metrics.csv','portable.raw','portable.fixed','portable.csv'){
            $artifact=Get-Item -LiteralPath (Join-Path $qa $name)
            if($artifact.LastWriteTimeUtc -lt $started -or !$artifact.Length){throw "Stale physics report $profile $name"}
            Copy-Item -LiteralPath $artifact.FullName -Destination (Join-Path $history "$profile-$name")
        }
    }
    if((Get-FileHash "$history/headless-trace.bin").Hash -ne (Get-FileHash "$history/full-trace.bin").Hash){
        throw 'Headless and editor physics traces differ'
    }
    foreach($name in 'portable.raw','portable.fixed'){
        if((Get-FileHash "$history/headless-$name").Hash -ne (Get-FileHash "$history/full-$name").Hash){
            throw "Physics determinism mismatch between profiles $name"
        }
    }
    $targets=foreach($app in "bin-$version/FuyaEngine.exe","bin-$version/FuyaPlayer.exe","player-$version/FuyaPlayer.exe"){
        $item=Get-Item -LiteralPath (Join-Path $work $app)
        if($item.VersionInfo.ProductVersion -ne "$version.0"){throw "Version mismatch: $app"}
        [pscustomobject]@{path=$app;sha256=(Get-FileHash -LiteralPath $item.FullName).Hash;bytes=$item.Length}
    }
    [pscustomobject]@{version=$version;performance=$Performance.IsPresent;gpuTier=$GpuTier;soakSeconds=$SoakSeconds
        passed=(!$perfError);performanceFailure=$(if($perfError){$perfError.Exception.Message})
        start=$started.ToString('o');finish=[DateTime]::UtcNow.ToString('o');results=$results;targets=$targets} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $history 'results.json') -Encoding utf8
    if($perfError){throw $perfError}
    return
}
$buildKind=if($CoreOnly){'core'}elseif($Headless){'headless'}elseif($PlayerOnly){'player'}else{'full'}
$build=if($buildKind -eq 'full'){Join-Path $work 'build'}else{Join-Path $work "build-$buildKind"}
[void][IO.Directory]::CreateDirectory((Join-Path $work 'tmp'))
$oldTemp=$env:TEMP
$oldTmp=$env:TMP
$env:TMP=$env:TEMP=Join-Path $work 'tmp'
try {
    $cmake=(Get-Command cmake.exe -ErrorAction SilentlyContinue).Source
    if(-not $cmake) {
        $finder=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
        $vs=& $finder -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $cmake=Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    }
    $ctest=Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
    $desktop='ON'
    if ($CoreOnly) { $desktop='OFF' } else {
        $deps=Join-Path $work 'deps'
        [void][IO.Directory]::CreateDirectory($deps)
        $readers=Join-Path $deps 'readers-18'
        [void][IO.Directory]::CreateDirectory($readers)
        $headers=@(
            @('ufbx.c','ufbx/ufbx/v0.20.0/ufbx.c','2F7DBFA8F2C7F45FE2D468B13FB8954EF8F502FEB43C264C70F29007CC68FA2A'),
            @('ufbx.h','ufbx/ufbx/v0.20.0/ufbx.h','05362D987B3BF646932D89758C43D94458620C409B51B06948A32D33B37472F3'),
            @('LICENSE','ufbx/ufbx/v0.20.0/LICENSE','0DD48EBADF52273C736256325C8F078C03C8BB4FACEE22A4122DE0AD3F615391'),
            @('json.hpp','nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp','AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63'),
            @('LICENSE.MIT','nlohmann/json/v3.12.0/LICENSE.MIT','46A65CFFD1EA955132D95A8DD921640714A8D6B537D2E4E482D31145AE95B603')
        )
        foreach($entry in $headers){
            $name,$uri,$sha=$entry
            $dest=Join-Path $readers $name
            if(-not (Test-Path -LiteralPath $dest)){
                Invoke-WebRequest -UseBasicParsing -Uri "https://raw.githubusercontent.com/$uri" -OutFile $dest
            }
            if((Get-FileHash -LiteralPath $dest).Hash -ne $sha){throw "$name checksum mismatch"}
        }
        $libraries=@(
            @('reactphysics3d','DanielChappuis/reactphysics3d','0.10.2','04B582249C57121618D9A821DE9371324E796C095307FB3C7B274B2C6319B21D','CMakeLists.txt'),
            @('cgltf','jkuhlmann/cgltf','1.15','A2F5F6DB978FD269A107E9284F4A7BAC5D1132CD7CC5E6464E60C8AFF81001D1','cgltf.h')
        )
        foreach($lib in $libraries){
            $name,$repo,$ver,$hash,$required=$lib
            $archive=Join-Path $deps "$name-v$ver.zip"
            if(-not (Test-Path -LiteralPath $archive)){
                Invoke-WebRequest -UseBasicParsing -Uri "https://codeload.github.com/$repo/zip/refs/tags/v$ver" -OutFile $archive
            }
            if((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash){throw "$name checksum mismatch"}
            if(-not (Test-Path -LiteralPath (Join-Path $deps "$name-$ver/$required"))){
                tar.exe -xf $archive -C $deps
                if($LASTEXITCODE){throw "$name extraction failed"}
            }
        }
        if($buildKind -eq 'full'){
            $ui=Join-Path $deps 'imgui-1.92.5-docking.zip'
            if(-not (Test-Path -LiteralPath $ui)) {
                Invoke-WebRequest -UseBasicParsing -Uri 'https://codeload.github.com/ocornut/imgui/zip/refs/tags/v1.92.5-docking' -OutFile $ui
            }
            if((Get-FileHash -LiteralPath $ui -Algorithm SHA256).Hash -ne 'c893a95aa68e8e7380ca7868adfb2b19c45b9c6e6777a3bdd945c945972c2264'){throw 'ImGui checksum mismatch'}
            if(-not (Test-Path -LiteralPath (Join-Path $deps 'imgui-1.92.5-docking\imgui.h'))){
                tar.exe -xf $ui -C $deps
                if($LASTEXITCODE){throw 'ImGui extraction failed'}
            }
        }
        $luaPath=Join-Path $deps 'lua-5.4.8.tar.gz'
        if(-not (Test-Path -LiteralPath $luaPath)){
           Invoke-WebRequest -UseBasicParsing -Uri 'https://www.lua.org/ftp/lua-5.4.8.tar.gz' -OutFile $luaPath
        }
        if((Get-FileHash -LiteralPath $luaPath -Algorithm SHA256).Hash -ne '4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae'){throw 'Lua checksum mismatch'}
        if (-not (Test-Path -LiteralPath (Join-Path $deps 'lua-5.4.8\src\lua.h'))) {
            tar.exe -xzf $luaPath -C $deps
            if ($LASTEXITCODE){throw 'Lua extraction failed'}
        }
        if($buildKind -eq 'full'){
            $zip=Join-Path $deps 'SDL3-devel-3.4.22-VC.zip'
            if(-not (Test-Path -LiteralPath $zip)) {
                Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-devel-3.4.22-VC.zip' -OutFile $zip
            }
            $expected='8e2abf2c6a0d91593b1cc9af6da5368f916da7fc8defae1bb1921247ba30954b'
            if((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $expected){throw 'SDL download checksum mismatch'}
            if(-not (Test-Path -LiteralPath (Join-Path $deps 'SDL3-3.4.22\cmake\SDL3Config.cmake'))) {
                Expand-Archive -LiteralPath $zip -DestinationPath $deps -Force
            }
        }
    }
    if($MemoryCheck){
        # Separate native-instrumentation tree. Never copy this runtime or
        # its ASan DLL into the editor or a shipping player.
        $san=Join-Path $work 'phase37/asan'
        & $cmake -S $root -B $san -G 'Visual Studio 17 2022' -A x64 -DFUYA_PROFILE=FULL -DFUYA_ASAN=ON -DBUILD_TESTING=ON
        if($LASTEXITCODE){throw 'Sanitizer configuration failed'}
        $tool=Get-ChildItem "$san/CMakeFiles/*/CMakeCXXCompiler.cmake" -File|Sort-Object LastWriteTimeUtc -Descending|Select-Object -First 1
        if((Get-Content $tool.FullName -Raw) -notmatch 'set\(CMAKE_CXX_COMPILER "(.+?/cl.exe)"\)'){throw 'MSVC compiler location missing'}
        $bin=Split-Path $Matches[1]
        if(!(Test-Path -LiteralPath "$bin/clang_rt.asan_dynamic-x86_64.dll")){throw 'Install the MSVC AddressSanitizer component'}
        $targets=@('fuya_tests','stream_tests','dynamics_tests','gameplay_tests','project_tests','session_tests','extensions_tests')
        & $cmake --build $san --config Release --parallel 3 --target $targets
        if($LASTEXITCODE){throw 'Sanitizer build failed'}
        $prevPath=$env:PATH
        $prevAsan=$env:ASAN_OPTIONS
        try {
            $env:PATH="$bin;$prevPath"
            $env:ASAN_OPTIONS='halt_on_error=1:alloc_dealloc_mismatch=1:exitcode=71:detect_leaks=0'
            foreach($name in $targets){
                $deps=& "$bin/dumpbin.exe" /nologo /dependents "$san/Release/$name.exe"
                if($LASTEXITCODE -or !($deps -match 'clang_rt.asan_dynamic-x86_64.dll')){throw "AddressSanitizer missing from $name"}
            }
            $qa=Join-Path $work ('phase37/memory/'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
            [void][IO.Directory]::CreateDirectory($qa)
            $checks=@('core','stream','gameplay','project','compatibility','engine_stability','session','extensions','dynamics','physics_accuracy','physics_replay','physics_portable')
            $pattern='^('+($checks -join '|')+')$'
            & $ctest --test-dir $san -C Release -j 1 -R $pattern --output-on-failure --no-tests=error --output-junit "$qa/asan.xml"
            if($LASTEXITCODE){throw "Sanitizer tests failed, see $qa"}
            [xml]$suite=Get-Content -LiteralPath "$qa/asan.xml" -Raw -Encoding UTF8
            $passes=@($suite.testsuite.testcase|Where-Object {$_.status -eq 'run' -and !$_.failure -and !$_.skipped}|ForEach-Object {$_.name})
            foreach($name in $checks){if($name -notin $passes){throw "Missing sanitizer check $name"}}
            $info=foreach($name in $targets){Get-FileHash -LiteralPath "$san/Release/$name.exe"}
            [pscustomobject]@{version=$version;instrumented=$info;tests=$passes;options=$env:ASAN_OPTIONS;passed=$true}|
                ConvertTo-Json -Depth 5 | Set-Content "$qa/results.json" -Encoding UTF8
            Write-Host "Memory checks passed $qa"
        }finally{$env:PATH=$prevPath;$env:ASAN_OPTIONS=$prevAsan}
        return
    }
    $engineProfile=if($CoreOnly){'FULL'}else{$buildKind.ToUpperInvariant()}
    $testing=if($PlayerOnly){'OFF'}else{'ON'}
    if($Headless){
        [void][IO.Directory]::CreateDirectory($build)
        # An aborted or untested rebuild must not inherit an older pass.
        '{}' | Set-Content -LiteralPath "$build/tested.json" -Encoding UTF8
        if(!$SkipTests){$headlessInputs=@(Get-FuyaAcceptanceInputs)}
    }
    & $cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64 -DFUYA_ASAN=OFF "-DFUYA_DESKTOP=$desktop" "-DFUYA_PROFILE=$engineProfile" "-DBUILD_TESTING=$testing" "-DFUYA_ALLOCATION_AUDIT=$($TraceAllocations.IsPresent)"
    if ($LASTEXITCODE) { throw 'Configuration failed' }
    & $cmake --build $build --config Release --parallel 4
    if ($LASTEXITCODE) { throw 'Compilation failed' }
    if (-not $SkipTests -and -not $PlayerOnly) {
        $reports=Join-Path $work 'acceptance'
        [void][IO.Directory]::CreateDirectory($reports)
        $result=Join-Path $reports "$buildKind.xml"
        if($Headless){
            $testExe=Join-Path $build 'Release/project_tests.exe'
            $receipt=[pscustomobject]@{version=$version;profile='headless';sha256=(Get-FileHash -LiteralPath $testExe).Hash;inputs=$headlessInputs}
        }
        & $ctest --test-dir $build -C Release -j 2 --output-on-failure --no-tests=error --output-junit $result
        if ($LASTEXITCODE) { throw 'Regression tests failed' }
        [xml]$suite=Get-Content -LiteralPath $result -Raw -Encoding UTF8
        $required=@('core','graph','surface')
        if(-not $CoreOnly){$required+=@('dynamics','physics_accuracy','physics_replay','physics_portable','curve','gltf','stream','gameplay','project','compatibility','engine_stability')}
        if($buildKind -eq 'full'){
            $required+=@('session','space','extensions','crash_diagnostics','expedition','highlands','dawn','frontier','orbit','effects',
                         'temple','temple_scene','studio_window','first_create','first_recover','first_win','first_loss')
            $gallery=(Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') |
                Where-Object {$_ -like 'FUYA_GALLERY:PATH=*'}) -replace '^FUYA_GALLERY:PATH=',''
            if($gallery -and (Test-Path -LiteralPath (Join-Path $gallery 'fort.glb'))){
                $required+=@('gallery_editor','gallery_route','gallery_player','gallery_study','gallery_residency','gallery_runtime')
            }
        }
        $passed=@($suite.testsuite.testcase|Where-Object {$_.status -eq 'run' -and !$_.failure -and !$_.skipped}|ForEach-Object {$_.name})
        foreach($test in $required){if($test -notin $passed){throw "Missing or skipped test: $test"}}
    }
    if($StabilitySeconds){
        $qa=Join-Path $work ('stability/'+$version+'-'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
        [void][IO.Directory]::CreateDirectory($qa)
        $sourceTest=Join-Path $build 'Release/project_tests.exe'
        $hash=(Get-FileHash -LiteralPath $sourceTest).Hash
        $test=Join-Path $qa 'project_tests.exe'
        Copy-Item -LiteralPath $sourceTest -Destination $test
        if((Get-FileHash -LiteralPath $test).Hash -ne $hash){throw 'Unexpected stability test binary'}
        $watch=[Diagnostics.Stopwatch]::StartNew()
        $process=Start-Process -FilePath $test -WindowStyle Hidden -WorkingDirectory $qa -ArgumentList @('--stability',"$StabilitySeconds") -PassThru -RedirectStandardOutput "$qa/run.log" -RedirectStandardError "$qa/error.log"
        if(!$process.WaitForExit([int](1000*($StabilitySeconds+180)))){
            $process.Kill()
            throw "Stability check timed out $qa"
        }
        $process.WaitForExit()
        Get-Content "$qa/run.log"
        $status=$process.ExitCode
        if($status){Get-Content "$qa/error.log"}
        if(!(Test-Path -LiteralPath "$qa/stability.csv")){throw "Incomplete stability run $qa (exit $status)"}
        if((Get-FileHash -LiteralPath $test).Hash -ne $hash){throw "Test executable changed while running"}
        $summary=Import-Csv -LiteralPath "$qa/stability.csv"
        if([double]$summary.seconds -lt $StabilitySeconds -or [long]$summary.ticks -ne 24*[long]$summary.cycles){throw 'Short stability trace'}
        $files=foreach($file in 'cycles.csv','steps.csv','stability.csv'){Get-FileHash -LiteralPath "$qa/$file"}
        [pscustomobject]@{version=$version;seconds=$StabilitySeconds;build=$buildKind;executable=$hash;files=$files;summary=$summary;elapsed=$watch.Elapsed.TotalSeconds;exitCode=$status;passed=($status -eq 0)}|
            ConvertTo-Json -Depth 6|Set-Content -LiteralPath "$qa/results.json" -Encoding UTF8
        Write-Host "Stability archive $qa"
        if($status -ne 0){throw "Stability run failed $qa (exit $status)"}
    }
    if($Headless -and !$SkipTests){
        Assert-FuyaHeadlessBuild $receipt $testExe
        $receipt | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$build/tested.json" -Encoding UTF8
    }
    if($HardwareMatrix -or $AdapterIndex -ge 0){Invoke-FuyaHardwareTrials}
    elseif($RuntimeSeconds){Invoke-FuyaRuntimeStress}
    if(!$TraceAllocations -and $buildKind -in 'full','player'){
        $folder=if($PlayerOnly){"player-$version"}else{"bin-$version"}
        & $cmake --install $build --config Release --prefix (Join-Path $work $folder)
        if ($LASTEXITCODE){ throw 'Packaging failed' }
    }
} finally {
    $env:TEMP=$oldTemp
    $env:TMP=$oldTmp
}
}finally{
    $env:FUYA_TRACE_STEPS=$oldTrace
    $env:FUYA_CACHE_DIR=$oldCache
}
