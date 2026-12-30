param([ValidateRange(0,7200)][int]$RuntimeSeconds=0,[ValidateSet(0,256,1024)][int]$RuntimeBodies=1024,[switch]$TraceSteps,[switch]$RequireNative,[switch]$TraceAllocations,[switch]$RequireStable60,
    [switch]$CpuBudget,[string]$BaselineTest,[ValidateRange(60,600)][int]$TrialSeconds=60,
    [ValidateRange(0,7200)][int]$BudgetSoakSeconds=0,[long]$CpuMask=15,[ValidateRange(0,8)][int]$LoadThreads=3,
    [switch]$MemoryCheck,[ValidateRange(0,7200)][int]$StabilitySeconds=0,[switch]$SkipTests,[switch]$CoreOnly,[switch]$Headless,[switch]$PlayerOnly,[switch]$Acceptance,[switch]$Performance,[string]$ReferenceCourt,[ValidateSet(3,5,7,9)][int]$Pairs=7,
    [ValidateRange(0,1800)][int]$SoakSeconds=0,[ValidateSet('Auto','Integrated','Discrete','High')][string]$GpuTier='Auto')
$ErrorActionPreference='Stop'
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
    readonly string path;
    readonly int pid;
    readonly Thread worker;
    volatile bool end;
    Exception fault;
    public int Tid {get;private set;}
    public long Samples {get;private set;}
    public ThreadSampler(int processID,string file){
        path=file;pid=processID;
        worker=new Thread(Run){IsBackground=true};
        worker.Start();
    }
    void Run(){
        IntPtr timer=IntPtr.Zero, handle=IntPtr.Zero;
        try {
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
                while(!end){
                    long tick=Stopwatch.GetTimestamp();
                    ulong cycles;
                    if(!QueryThreadCycleTime(handle,out cycles))throw new Exception("Thread clock unavailable");
                    long sampled=Stopwatch.GetTimestamp();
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
        if(fault!=null)throw new Exception("Thread sampler failed",fault);
        if(Samples==0)throw new Exception("No thread samples");
    }
 }
}
"@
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
    $oldBodies=$env:FUYA_STRESS_BODIES
    $oldNative=$env:FUYA_NATIVE
    $child=$null;$sampler=$null
    try{
        $env:FUYA_STRESS_BODIES="$RuntimeBodies"
        if($RequireNative){$env:FUYA_NATIVE='strict'}
        $child=Start-Process -FilePath $app -PassThru -WindowStyle Hidden -WorkingDirectory $dir `
            -ArgumentList @('--stress-runtime',"$RuntimeSeconds") -RedirectStandardOutput "$dir/run.log" -RedirectStandardError "$dir/error.log"
        if($TraceSteps){$sampler=[Fuya.ThreadSampler]::new($child.Id,"$dir/scheduler.csv")}
        if(!$child.WaitForExit(1000*($RuntimeSeconds+240))){throw "Runtime watchdog timeout $dir"}
        $child.WaitForExit()
        $status=$child.ExitCode
    }finally{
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
    $steps=if($RuntimeBodies){[long]$s.ticks}else{0}
    $native=([int]$s.backend -eq 12 -and [long]$s.native_frames -eq [long]$s.frames -and
        [long]$s.temporary_textures -eq 0 -and [long]$s.field_copies -ge [long]$s.frames)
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
    $valid=($accounted -and (!$RequireNative -or $native) -and [double]$s.seconds -ge $RuntimeSeconds -and [int]$s.frames -gt 0 -and
        [long]$s.physics_steps -eq $steps -and [long]$s.lua_calls -eq [long]$s.ticks -and
        [long]$s.rp_steps -gt 0 -and [long]$s.reloads -gt 0 -and [long]$s.async_assets -gt 0 -and
        [long]$s.gpu_valid -gt 0 -and [int]$s.software -eq 0 -and
        (!$TraceSteps -or $sampler.Tid -eq [int]$s.thread_id))
    $files=foreach($name in 'frames','gpu','physics','memory','summary'){Get-FileHash -LiteralPath "$data/$name.csv"}
    if($TraceSteps){$files+=Get-FileHash -LiteralPath "$dir/scheduler.csv"}
    $runtimeInputs|Export-Csv -LiteralPath "$dir/inputs.csv" -Encoding UTF8 -NoTypeInformation
    [pscustomobject]@{version=$version;started=$started.ToString('o');requested=$RuntimeSeconds;
        bodies=$RuntimeBodies;sampled=$TraceSteps.IsPresent;summary=$s;files=$files;executables=$check;
        stable60=$stable;requireStable60=$RequireStable60.IsPresent;privateDriftMiB=$drift;risingIntervals=$rises;sustainedGrowth=$growth;
        game=$hash;allocationAudit=$TraceAllocations.IsPresent;requireNative=$RequireNative.IsPresent;nativeCoverage=$native;coverage=$valid} | ConvertTo-Json -Depth 5 | Set-Content "$dir/results.json" -Encoding UTF8
    if(!$valid){throw "Incomplete hardware runtime coverage $dir"}
    if($growth){throw "Sustained private memory growth $dir"}
    if($RequireStable60 -and !$stable){throw "60 Hz budget failed $dir"}
    Write-Host "Verified coverage: $($s.frames) frames, $($s.ticks) game ticks, $($s.reloads) imports"
}

# Run the exact archived Release binary under controlled, process-local
# contention. No changes to the system scheduler, power policy or priorities.
function Invoke-FuyaPressureTrial([string]$exe,[string]$qa,[int]$seconds,[long]$mask,[int]$load) {
    if(!('Fuya.CpuLoad37' -as [type])){
        Add-Type -TypeDefinition @"
using System;
using System.Threading;
using System.Runtime.InteropServices;
namespace Fuya {
    public sealed class CpuLoad37 : IDisposable {
        [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
        [DllImport("kernel32.dll")] static extern UIntPtr SetThreadAffinityMask(IntPtr h,UIntPtr affinity);
        [DllImport("kernel32.dll")] static extern bool GetSystemTimes(out ulong idle,out ulong kernel,out ulong user);
        public static ulong[] SampleSystem() {
            ulong i,k,u;
            if(!GetSystemTimes(out i,out k,out u))throw new InvalidOperationException("Cannot read CPU utilization");
            return new ulong[]{i,k+u};
        }
        readonly Thread[] workers;
        readonly CountdownEvent ready;
        readonly long[] counts;
        volatile bool stop;
        int failed;
        public const int BlocksPerSecond=8000;
        public long[] Counts {get{return (long[])counts.Clone();}}
        public CpuLoad37(long mask,int count) {
            workers=new Thread[count];
            counts=new long[count];
            ready=new CountdownEvent(count);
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
                        long work=0;
                        ulong v=(ulong)(n+5);
                        // Release a fixed batch every 20 ms. Late batches are
                        // caught up, never silently dropped or scaled by CPU speed.
                        var clock=System.Diagnostics.Stopwatch.StartNew();
                        while(!stop) {
                            long due=(clock.ElapsedMilliseconds/20+1)*(BlocksPerSecond/50);
                            if(work>=due){Thread.Sleep(1);continue;}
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
            ready.Dispose();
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
    $loadSession=$null;$child=$null;$sampler=$null
    try {
        $hostProcess.ProcessorAffinity=[IntPtr]$mask
        $loadSession=[Fuya.CpuLoad37]::new($mask,$load)
        Start-Sleep -Milliseconds 600
        $started=[datetime]::UtcNow
        $hostProcess.Refresh();$cpu0=$hostProcess.TotalProcessorTime.TotalSeconds
        $prior=$loadSession.Counts
        $previous=[Fuya.CpuLoad37]::SampleSystem()
        $samples=[Collections.Generic.List[object]]::new()
        $timer=[Diagnostics.Stopwatch]::StartNew()
        $child=Start-Process -FilePath $app -ArgumentList @('--stability',"$seconds") -PassThru -WindowStyle Hidden -WorkingDirectory $qa -RedirectStandardOutput "$qa/run.log" -RedirectStandardError "$qa/error.log"
        if($TraceSteps){$sampler=[Fuya.ThreadSampler]::new($child.Id,"$qa/scheduler.csv")}
        if($child.ProcessorAffinity.ToInt64() -ne $mask){throw 'Child affinity not inherited'}
        # Sample the machine as a whole without inspecting other applications
        # or making the solver thread perform instrumentation or file I/O.
        do {
            $exited=$child.WaitForExit(5000)
            $sample=[Fuya.CpuLoad37]::SampleSystem()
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
        if($loadSession){$loadSession.Dispose()}
        $hostProcess.ProcessorAffinity=$oldMask
        if($child -and !$child.HasExited){$child.Kill();$child.WaitForExit()}
        if($sampler){$sampler.Dispose()}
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
        $first=Get-Content "$qa/phases.csv" -TotalCount 2|ConvertFrom-Csv
        if(!$first -or [int]$first.tid -ne $sampler.Tid){throw "Thread ID mismatch $qa"}
        $files+=Get-FileHash -LiteralPath "$qa/phases.csv","$qa/scheduler.csv"
    }
    $cpu=$used/$timer.Elapsed.TotalSeconds
    $rates=@(for($i=0;$i -lt $load;$i++){($done[$i]-$prior[$i])/$timer.Elapsed.TotalSeconds})
    $valid=$valid -and (!$load -or ($cpu -gt 0 -and !@($rates|Where-Object {[Math]::Abs($_/[Fuya.CpuLoad37]::BlocksPerSecond-1) -gt .025}).Count))
    $info=[pscustomobject]@{started=$started.ToString('o');requested=$seconds;exe=$expected;cpuMask=$mask;logicalCPUs=$bits;loadThreads=$load
       loadCoreSeconds=$used;averageCpuLoad=$cpu;workPerSecond=$rates;targetPerSecond=[Fuya.CpuLoad37]::BlocksPerSecond;elapsed=$timer.Elapsed.TotalSeconds;exitCode=$status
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
    if($RuntimeSeconds){Invoke-FuyaRuntimeStress}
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
