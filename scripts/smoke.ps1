param([string]$Executable,[string]$ShippingPlayer,[string[]]$Scenes=@('studio','temple','editor','river','sun','demo','sweep','terrain'),
    [string]$ReferenceCourt,[string]$CandidateCourt,[ValidateSet(3,5,7,9)][int]$Pairs=7,
    [ValidateRange(0,1800)][int]$SoakSeconds=0,
    [ValidateSet('Auto','Integrated','Discrete','High')][string]$GpuTier='Auto')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$source=Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw
if($source -notmatch 'project\(FuyaEngine\s+VERSION\s+(\d+\.\d+\.\d+)'){throw 'Missing engine version'}
$version=$Matches[1]
$work=Join-Path $root '.codex'
# Dedicated benchmark. It never changes the chosen executables or overwrites a run.
$soakOnly='soak' -in $Scenes
if($SoakSeconds -and !$soakOnly -and 'performance' -notin $Scenes){throw 'Use -SoakSeconds with performance or soak'}
if($soakOnly -or 'performance' -in $Scenes){
    if($Scenes.Count -ne 1){throw 'Run the performance gate on an idle device, separately from smoke tests.'}
    # Performance acceptance always exercises both continuous traces.
    if(!$SoakSeconds){$SoakSeconds=240}
    if(!$soakOnly){
        if(!$ReferenceCourt){$ReferenceCourt=Join-Path $work 'phase32/final/Court.exe'}
        $reference=(Resolve-Path -LiteralPath $ReferenceCourt).Path
    }
    if(!$CandidateCourt){$CandidateCourt=Join-Path $work 'build/.codex/qa/gallery/solo/Court.exe'}
    $candidate=(Resolve-Path -LiteralPath $CandidateCourt).Path
    $category=if($soakOnly){'soak'}else{'performance'}
    $out=Join-Path $work ($category+'/'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmssfff'))
    [void][IO.Directory]::CreateDirectory($out)
    Write-Output "Performance report: $out"
    $oldTemp=$env:TEMP
    $oldTmp=$env:TMP
    $oldCache=$env:FUYA_CACHE_DIR
    $env:TEMP=$env:TMP=$out
    try {
    $env:FUYA_CACHE_DIR=Join-Path $work 'phase33/runtime-cache'
    [void][IO.Directory]::CreateDirectory($env:FUYA_CACHE_DIR)
    # Map PE resources as data, without running either image. Match the entire
    # scene document and every embedded asset, independently of engine version.
    if(-not ('FuyaCourtMetricsV1' -as [type])){
    $refs=if($PSVersionTable.PSEdition -eq 'Core'){
        @((Get-ChildItem -LiteralPath "$PSHOME/ref" -Filter '*.dll').FullName) +
        @((Get-ChildItem -LiteralPath $PSHOME -Filter 'System.Private.Windows*.dll').FullName) +
        @([Drawing.Bitmap].Assembly.Location)
    }else{@('System.Drawing')}
    Add-Type -ReferencedAssemblies $refs -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Drawing;
using System.Drawing.Imaging;
using System.Security.Cryptography;
public static class FuyaCourtMetricsV1 {
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern IntPtr LoadLibraryEx(string file,IntPtr reserved,uint flags);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindResource(IntPtr module,string id,IntPtr type);
    [DllImport("kernel32.dll")] static extern IntPtr LoadResource(IntPtr module,IntPtr resource);
    [DllImport("kernel32.dll")] static extern IntPtr LockResource(IntPtr data);
    [DllImport("kernel32.dll")] static extern int SizeofResource(IntPtr module,IntPtr resource);
    [DllImport("kernel32.dll")] static extern bool FreeLibrary(IntPtr module);
    public static string Payload(string file) {
        var m=LoadLibraryEx(file,IntPtr.Zero,0x22);
        if(m==IntPtr.Zero)throw new Exception("Cannot map "+file);
        try{
            var r=FindResource(m,"FUYA_GAME",new IntPtr(10));
            if(r==IntPtr.Zero)throw new Exception("Missing FUYA_GAME in "+file);
            int size=SizeofResource(m,r);
            var data=LockResource(LoadResource(m,r));
            if(size<=0||data==IntPtr.Zero)throw new Exception("Invalid scene resource");
            byte[] block=new byte[65536];
            using(var hash=SHA256.Create()){
                for(int i=0;i<size;){
                    int n=Math.Min(size-i,block.Length);
                    Marshal.Copy(IntPtr.Add(data,i),block,0,n);
                    hash.TransformBlock(block,0,n,block,0);
                    i+=n;
                }
                hash.TransformFinalBlock(block,0,0);
                return BitConverter.ToString(hash.Hash).Replace("-","");
            }
        }finally{FreeLibrary(m);}
    }
    static byte[] Pixels(Bitmap b,int w,int h){
        if(b.Width!=w||b.Height!=h)throw new Exception("Unexpected capture size");
        var data=b.LockBits(new Rectangle(0,0,w,h),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
        try{
            var bytes=new byte[w*h*4];
            for(int i=0;i<h;++i)Marshal.Copy(IntPtr.Add(data.Scan0,i*data.Stride),bytes,i*w*4,w*4);
            return bytes;
        }finally{b.UnlockBits(data);}
    }
    public static double[] Compare(string reference,string candidate,int w,int h){
        byte[] a,b;
        using(var src=new Bitmap(reference))a=Pixels(src,w,h);
        using(var src=new Bitmap(candidate))b=Pixels(src,w,h);
        double err=0,abs=0,changed=0,bad=0,score=0,total=0,light=0,sq=0;
        for(int y=0;y<h;y+=8)for(int x=0;x<w;x+=8){
            double sa=0,sb=0,aa=0,bb=0,ab=0,n=0;
            for(int v=y;v<Math.Min(h,y+8);++v)for(int u=x;u<Math.Min(w,x+8);++u){
                int i=(v*w+u)*4,peak=0;
                for(int j=i;j<i+3;j++){
                    int d=Math.Abs(a[j]-b[j]);err+=d*d;abs+=d;peak=Math.Max(peak,d);
                }
                if(peak>0)changed++;
                if(peak>8)bad++;
                double l=.0722*a[i]+.7152*a[i+1]+.2126*a[i+2];
                double r=.0722*b[i]+.7152*b[i+1]+.2126*b[i+2];
                sa+=l;sb+=r;aa+=l*l;bb+=r*r;ab+=l*r;n++;
            }
            light+=sa;sq+=aa;
            double p=sa/n,q=sb/n;
            score+=n*((2*p*q+6.5025)*(2*(ab/n-p*q)+58.5225))/
                      ((p*p+q*q+6.5025)*(aa/n+bb/n-p*p-q*q+58.5225));
            total+=n;
        }
        if(sq/total-Math.Pow(light/total,2)<25)throw new Exception("Flat reference image");
        return new double[]{score/total,err==0?999:10*Math.Log10(255*255*3*total/err),abs/(3*total),changed,bad/total};
    }
}
'@
    }
    $limits=[ordered]@{
        minGpuCoverage=0.95;frameP50Ratio=1.10;frameP95Ratio=1.15;gpuP95Ratio=1.15
        maxHitchIncrease=0.03;privateRatio=1.05;maxGrowthMiB=32;ssimMin=0.995;psnrMin=42;maxDelta8=0.005
        frameP99Ratio=1.10;low1Ratio=0.90;hitchMs=50;maxSoakP99=1000.0/30;minSoakLow1=30;maxSoakBursts=0
        targetBudgetFraction=0.99;targetLow1=60
    }
    $errors=[Collections.Generic.List[string]]::new()
    $traceFailures=[Collections.Generic.List[string]]::new()
    $soakGeometry=@{}
    function Assert-CourtMetric($condition,[string]$name){if(!$condition){$errors.Add($name)}}
    function New-CourtGate([string]$scope,[string]$metric,[double]$actual,[string]$op,[double]$limit){
        [pscustomobject]@{
            scope=$scope;metric=$metric;actual=$actual;op=$op;limit=$limit
            passed=$(if($op -eq '>='){$actual -ge $limit}else{$actual -le $limit})
        }
    }
    # Short routes have equal lengths. Long runs finish their final loop and can
    # cover different frame counts, so compare burst rates per thousand frames.
    function Compare-CourtTail([string]$scope,$before,$after){
        New-CourtGate $scope 'frameP99' $after.frameP99 '<=' ($before.frameP99*$limits.frameP99Ratio)
        New-CourtGate $scope 'low1Fps' $after.low1Fps '>=' ($before.low1Fps*$limits.low1Ratio)
        foreach($key in 'hitchBursts','hitchBurstFrames'){
            New-CourtGate $scope ($key+'Per1k') (1000.0*$after.$key/$after.frames) '<=' (1000.0*$before.$key/$before.frames)
        }
        New-CourtGate $scope 'longestHitch' $after.longestHitch '<=' $before.longestHitch
    }
    function Test-CourtStability($series){
        New-CourtGate 'absolute' 'frameP99' $series.frameP99 '<=' $limits.maxSoakP99
        New-CourtGate 'absolute' 'low1Fps' $series.low1Fps '>=' $limits.minSoakLow1
        New-CourtGate 'absolute' 'hitchBursts' $series.hitchBursts '<=' $limits.maxSoakBursts
    }
    function Test-Court60($series){
        return ($series.budget60 -ge $limits.targetBudgetFraction -and $series.low1Fps -ge $limits.targetLow1)
    }
    # Tiers are performance targets, never requests to change resolution,
    # geometry or shaders. Auto reads the renderer's active adapter, not the
    # first entry in the system's GPU inventory. Missing data must be visible.
    $tierProfiles=[ordered]@{
        Integrated=[pscustomobject]@{fps=45;budgetFps=30;coverage=.95;maxP99=1000./30;low1=30}
        Discrete=[pscustomobject]@{fps=60;budgetFps=50;coverage=.95;maxP99=25;low1=40}
        High=[pscustomobject]@{fps=90;budgetFps=60;coverage=.99;maxP99=1000./60;low1=60}
    }
    function Get-CourtTier([string]$requested,$hardware,$series,[double[]]$frames){
        # ValidateSet is case-insensitive. Keep profile keys stable for JSON and JS.
        $requested=(@('Auto','Integrated','Discrete','High') -eq $requested)[0]
        $detected=$null
        if($null -ne $hardware.gpu_uma){
            if($hardware.gpu_uma.first -eq 1){$detected='Integrated'}
            elseif($hardware.gpu_uma.first -eq 0 -and $hardware.gpu_dedicated_mib.first -gt 0){
                $detected=if($hardware.gpu_dedicated_mib.first -ge 8192){'High'}else{'Discrete'}
            }
        }
        $selected=if($requested -eq 'Auto'){$detected}else{$requested}
        $rule=if($selected){$tierProfiles[$selected]}
        $coverage=$null;$checks=@()
        if($rule){
            $eligible=0
            $ms=1000.0/$rule.budgetFps
            foreach($v in $frames){if($v -le $ms){++$eligible}}
            $coverage=$eligible/$frames.Length
            $checks=@(
                New-CourtGate 'tier' 'fps' $series.fps '>=' $rule.fps
                New-CourtGate 'tier' 'budgetCoverage' $coverage '>=' $rule.coverage
                New-CourtGate 'tier' 'frameP99' $series.frameP99 '<=' $rule.maxP99
                New-CourtGate 'tier' 'low1Fps' $series.low1Fps '>=' $rule.low1
            )
        }
        $failed=@(
            if(!$rule){'adapterUnknown'}
            foreach($g in $checks){if(!$g.passed){$g.metric}}
        )
        [pscustomobject]@{
            requested=$requested;detected=$detected;selected=$selected
            profiles=$tierProfiles;gates=$checks;budgetCoverage=$coverage
            failures=$failed;passed=(!$failed.Count)
        }
    }
    # The legacy build can lack architecture and memory columns. Compare every
    # known device identity across the A/B and soak processes, including older
    # versions with only WDDM vendor and device IDs.
    function Test-CourtAdapter($records){
        foreach($key in 'vendor','device','gpu_uma','gpu_dedicated_mib','vrs_tier'){
            $known=$null
            foreach($m in $records){
                if(!$m -or !$m.$key){continue}
                $v=if($key -in 'vendor','device'){$m.$key}else{$m.$key.first}
                if($null -ne $known -and $known -ne $v){return $false}
                $known=$v
            }
        }
        return $true
    }
    function Get-CourtQuantile([double[]]$samples,[double]$q){
        if(!$samples.Length){throw 'Empty samples'}
        [array]::Sort($samples)
        return $samples[[int][Math]::Ceiling($samples.Length*$q)-1]
    }
    # Keep the wall-clock series in route order. Sorting it here would erase
    # stalls that span several consecutive frames.
    function Get-CourtPacing([double[]]$samples){
        if(!$samples.Length){throw 'Empty pacing samples'}
        $met=0;$streak=0;$longest=0
        $burst=0;$burstCount=0;$burstFrames=0;$peakBurst=0
        foreach($ms in $samples){
            if($ms -le (1000.0/60)){++$met;$streak=0}
            else{++$streak;$longest=[Math]::Max($longest,$streak)}
            # A single hitch remains in hitchCount but never forms a burst.
            if($ms -lt $limits.hitchMs){$burst=0;continue}
            ++$burst
            if($burst -eq 2){++$burstCount;$burstFrames+=2}
            elseif($burst -gt 2){++$burstFrames}
            if($burst -ge 2){$peakBurst=[Math]::Max($burst,$peakBurst)}
        }
        $rank=$samples.Clone()
        [array]::Sort($rank)
        $tail=[int][Math]::Ceiling($rank.Length/100.0)
        $sum=0.0
        for($i=$rank.Length-$tail;$i -lt $rank.Length;++$i){$sum+=$rank[$i]}
        [pscustomobject]@{
            met60=$met;budget60=$met/$samples.Length;overBudgetStreak=$longest
            frameMax=$rank[-1];low1Fps=1000.0*$tail/$sum
            hitchBursts=$burstCount;hitchBurstFrames=$burstFrames;longestHitch=$peakBurst
        }
    }
    # Submission counters and timestamps arrive on different clocks. Count
    # physical draws only for valid GPU rows. Never treat absent timings as zeros.
    $drawFields='triangles','lod_triangles_saved','draws','shadows','merged_draws','merged_shadows'
    $cpuFields='cull_candidates','cull_rejected','cull_groups','render_jobs','binds_skipped'
    $scheduleFields='graph_passes','command_lists','worker_lists','indirect_draws','occlusion_candidates','lod_tests','lod_reduced'
    $loadFields='async_assets','async_jobs','workers'
    # DX12 fields belong to the submitted frame. Queue depth is an instantaneous
    # gauge; cache hits and misses are cumulative, including the warm-up.
    $dxTiming='fence_ms','acquire_ms','allocator_ms'
    $dxWork='native_draws','async_dispatches','hiz_texels'
    $dxGauge='queue_depth','hiz_levels'
    $dxCache='pso_hits','pso_misses'
    $dxCounters=$dxWork+$dxGauge+$dxCache
    function Test-CourtNative($r,$previous){
        foreach($key in $dxTiming){
            if($r.$key -notmatch '^[0-9]+(?:\.[0-9]+)?$' -or !([double]$r.$key -lt 60000)){throw "Invalid timing $key at $($r.sample)"}
        }
        if([double]$r.fence_ms+[double]$r.allocator_ms+[double]$r.acquire_ms -gt ([double]$r.begin_ms+.003)){
            throw "DX12 timing exceeds frame begin at $($r.sample)"
        }
        foreach($key in $dxCounters){
            if($r.$key -notmatch '^[0-9]+$'){throw "Invalid native counter $key at $($r.sample)"}
        }
        if($previous){
            foreach($key in $dxCache){
                if([long]$r.$key -lt [long]$previous.$key){throw "Cache total decreased for $key at $($r.sample)"}
            }
        }
    }
    function Add-CourtNativeMetrics($metrics,$rows){
        foreach($key in ($dxTiming+$dxWork+$dxGauge)){
            [double[]]$samples=$rows.$key
            $median=Get-CourtQuantile $samples .5
            if($key -in $dxTiming){
                $metrics[$key]=$median
            }else{
                $metrics[$key+'_p50']=$median
                if($key -in $dxWork){$metrics[$key+'_total']=($samples|Measure-Object -Sum).Sum}
            }
            $metrics[$key+'_p95']=Get-CourtQuantile $samples .95
            $metrics[$key+'_max']=$samples[-1]
        }
        foreach($key in $dxCache){
            $totals=$rows.$key
            $metrics[$key]=[long]$totals[-1]
            $metrics[$key+'_first']=[long]$totals[0]
        }
    }
    # New builds attach queue and memory counters to every submission. Sensor
    # values repeat until the next driver poll. Count each poll once, discard
    # missing fields and never present unsupported sensors as zero.
    $queueColumns='queue_limit','queue_after','queue_changes','native_resident_bytes','texture_reuse','texture_imports'
    $renderColumns='prepass_draws','prepass_triangles','early_draws','vrs_draws','gpu_materials','material_tables','table_reuse','pool_hits','pool_bytes'
    $capabilities='gpu_uma','gpu_dedicated_mib','vrs_tier'
    $predictionColumns='prediction_ms','resolution_changes','resolution_state'
    $queueColumns+=$renderColumns+$capabilities+$predictionColumns
    $healthColumns='gpu_busy_pct','gpu_process_pct','gpu_clock_mhz','gpu_temp_c','local_used_mib','local_budget_mib','nonlocal_used_mib','nonlocal_budget_mib'
    function New-CourtTelemetry($first){
        if('queue_limit' -notin $first.PSObject.Properties.Name){return}
        $values=@{}
        foreach($k in ($queueColumns+$healthColumns+'gpu_age_ms')){$values[$k]=[Collections.Generic.List[double]]::new()}
        @{values=$values;ids=[Collections.Generic.HashSet[long]]::new();sums=@{};counts=@{};vendor=0;device=0}
    }
    function Add-CourtTelemetry($monitor,$r){
        foreach($k in $queueColumns){
            if($null -eq $r.$k){continue}
            $v=$r.$k
            if($k -eq 'prediction_ms'){
                if($v -match '^-1(?:\.0+)?$'){continue}
                if($v -notmatch '^[0-9]+(?:\.[0-9]+)?$'){throw "Invalid $k at $($r.sample)"}
            }elseif($k -in $capabilities){
                if($v -match '^-1(?:\.0+)?$'){continue}
                if($v -notmatch '^[0-9]+(?:\.[0-9]+)?$' -or
                   ($k -eq 'gpu_uma' -and $v -notin '0','1') -or ($k -eq 'vrs_tier' -and $v -notin '0','1','2')){
                    throw "Invalid $k at $($r.sample)"
                }
                if($monitor.values[$k].Count -and $monitor.values[$k][0] -ne [double]$v){throw "Adapter changed $k at $($r.sample)"}
            }elseif($v -notmatch '^[0-9]+$'){throw "Invalid $k at $($r.sample)"}
            $monitor.values[$k].Add([double]$v)
        }
        if(![long]$r.gpu_frame){return}
        if([long]$r.gpu_vendor){
            if($monitor.vendor -and ($monitor.vendor -ne [long]$r.gpu_vendor -or $monitor.device -ne [long]$r.gpu_device)){
                throw "Adapter changed at $($r.sample)"
            }
            $monitor.vendor=[long]$r.gpu_vendor;$monitor.device=[long]$r.gpu_device
        }
        if([long]$r.health_sample -le 0){return}
        if($r.gpu_age_ms -match '^[0-9]+(?:\.[0-9]+)?$'){$monitor.values.gpu_age_ms.Add([double]$r.gpu_age_ms)}
        if(!$monitor.ids.Add([long]$r.health_sample)){return}
        foreach($k in $healthColumns){
            if($r.$k -notmatch '^[0-9]+(?:\.[0-9]+)?$'){continue}
            $v=[double]$r.$k
            if($k -in 'gpu_busy_pct','gpu_process_pct' -and $v -gt 100){continue}
            $monitor.values[$k].Add($v)
            $monitor.sums[$k]=[double]$monitor.sums[$k]+$v
            $monitor.counts[$k]=[int]$monitor.counts[$k]+1
        }
    }
    function Get-CourtTelemetry($monitor){
        if(!$monitor){return}
        $result=[ordered]@{polls=$monitor.ids.Count;vendor=$monitor.vendor;device=$monitor.device}
        foreach($k in ($queueColumns+$healthColumns+'gpu_age_ms')){
            $v=$monitor.values[$k]
            if(!$v.Count){continue}
            $t=$v.ToArray()
            $result[$k]=[pscustomobject]@{
                samples=$v.Count;first=$v[0];last=$v[-1];p50=Get-CourtQuantile $t .5
                min=$t[0];max=$t[-1];p95=Get-CourtQuantile $t .95;sum=($t|Measure-Object -Sum).Sum
            }
        }
        [pscustomobject]$result
    }
    function Get-CourtSeries([double[]]$samples){
        $pace=Get-CourtPacing $samples
        $ms=0.0;$hitches=0
        foreach($dt in $samples){$ms+=$dt;if($dt -ge $limits.hitchMs){++$hitches}}
        [pscustomobject]@{
            frames=$samples.Length;seconds=$ms/1000;fps=$samples.Length*1000/$ms
            met60=$pace.met60;budget60=$pace.budget60;hitchCount=$hitches;hitches=$hitches/$samples.Length
            low1Fps=$pace.low1Fps;frameMax=$pace.frameMax;overBudgetStreak=$pace.overBudgetStreak
            hitchBursts=$pace.hitchBursts;hitchBurstFrames=$pace.hitchBurstFrames;longestHitch=$pace.longestHitch
            frameP50=Get-CourtQuantile $samples .5
            frameP95=Get-CourtQuantile $samples .95
            frameP99=Get-CourtQuantile $samples .99
        }
    }
    # Pooled tail gates supplement the independent per-run median gates.
    function Get-CourtPairs($runs,$frameTimes,[int]$count){
        $result=[ordered]@{}
        foreach($prefix in 'reference','candidate'){
            $traces=@($runs|Where-Object name -like "$prefix-*")
            $samples=foreach($trace in $traces){$frameTimes[$trace.name]}
            $series=Get-CourtSeries $samples
            # A restart between two independent processes ends a streak.
            $series.overBudgetStreak=($traces|Measure-Object overBudgetStreak -Maximum).Maximum
            $series.longestHitch=($traces|Measure-Object longestHitch -Maximum).Maximum
            $series.hitchBursts=($traces|Measure-Object hitchBursts -Sum).Sum
            $series.hitchBurstFrames=($traces|Measure-Object hitchBurstFrames -Sum).Sum
            $result[$prefix]=$series
        }
        $wins=0
        $gains=foreach($i in 1..$count){
            $old=$runs|Where-Object name -eq "reference-$i"
            $now=$runs|Where-Object name -eq "candidate-$i"
            if($now.fps -gt $old.fps){++$wins}
            $now.fps/$old.fps-1
        }
        if($result.candidate.hitchCount){
            $parts=[ordered]@{}
            foreach($key in ($dxTiming+@('begin_ms','record_ms','present_ms','wall_ms'))){
                $parts[$key]=($runs|Where-Object name -like 'candidate-*'|Measure-Object -Property ('hitch_'+$key+'_sum') -Sum).Sum/$result.candidate.hitchCount
            }
            $result.hitchMeans=$parts
        }
        $result.fasterPairs=$wins
        $result.medianDelta=Get-CourtQuantile $gains .5
        [pscustomobject]$result
    }
    function Invoke-CourtRun([string]$name,[string]$mode,[string]$path){
        $dir=Join-Path $out $name
        [void][IO.Directory]::CreateDirectory($dir)
        $timeout=220
        if($mode -like '--soak-court=*'){$timeout+=$SoakSeconds}
        $process=Start-Process -FilePath $path -WorkingDirectory $dir -ArgumentList $mode -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $dir 'stderr.log')
        $timer=[Diagnostics.Stopwatch]::StartNew()
        [long]$privateMax=0
        [long]$workingMax=0
        $trace=[Collections.Generic.List[string]]::new()
        $trace.Add('elapsed_ms,private_bytes,working_bytes')
        try{
            while(!$process.WaitForExit(16)){
                if($timer.Elapsed.TotalSeconds -gt $timeout){$process.Kill();throw "Timed out $name"}
                $process.Refresh()
                if($process.HasExited){break}
                try{$p=$process.PrivateMemorySize64;$w=$process.WorkingSet64}
                catch{if($process.HasExited){break};throw}
                if($p -le 0){continue}
                $trace.Add("$($timer.ElapsedMilliseconds),$p,$w")
                $privateMax=[Math]::Max($privateMax,$p)
                $workingMax=[Math]::Max($workingMax,$w)
            }
            $process.WaitForExit()
            if($process.ExitCode -ne 0){throw "$name exit $($process.ExitCode), see $dir/stderr.log"}
        }finally{
            $process.Dispose()
            [IO.File]::WriteAllLines((Join-Path $dir 'process.csv'),$trace)
        }
        if($trace.Count -lt 10){throw "Too few process samples $name"}
        if($mode -ne '--bench-court'){return}
        $rows=@(Import-Csv -LiteralPath (Join-Path $dir '.codex/qa/walk.csv'))
        return Measure-CourtRoute $name $rows $privateMax $workingMax
    }
    function Measure-CourtRoute([string]$name,[object[]]$rows,[long]$privateMax,[long]$workingMax){
        if($rows.Count -ne 194){throw "Route length changed in $name"}
        if(!$inputLock.backend){$inputLock.backend=$rows[0].backend}
        if($inputLock.backend -notin '11','12'){throw 'Invalid backend'}
        $gpu=@();$wall=@();$hitches=0
        $timed=$name.StartsWith('candidate')
        $columns=$rows[0].PSObject.Properties.Name
        $monitor=New-CourtTelemetry $rows[0]
        $hasBatch='merged_draws' -in $columns -and 'merged_shadows' -in $columns
        if(('merged_draws' -in $columns) -ne ('merged_shadows' -in $columns)){throw "Incomplete draw accounting in $name"}
        $hasSchedule=$timed -or 'graph_passes' -in $columns -or 'lod_triangles_saved' -in $columns
        $hasWork=$hasSchedule -or ('cull_candidates' -in $columns)
        $workFields=$cpuFields
        if($hasSchedule){$workFields=$cpuFields+$scheduleFields}
        $requiredFields='sample,wall_ms,gpu_frame,gpu_ms,spatial_ms,triangles,draws,shadows,backend,width,height,render_edge,resolve_edge,history_frames,ao_samples'
        if($timed){
            $requiredFields+=',solid_ms,visibility_ms,foliage_ms,overlay_ms,begin_ms,record_ms,update_ms,render_cpu_ms,present_ms,prepare_gpu_ms,shadow_gpu_ms,world_gpu_ms,post_gpu_ms,material_bytes,texture_bytes,mesh_bytes,instance_bytes,target_bytes,denied,texture_uploads,model_uploads'
            $requiredFields+=','+(($dxTiming+$dxCounters) -join ',')
        }
        if($hasWork){
            $requiredFields+=',merged_draws,merged_shadows,asset_wait_ms,'+(($workFields+$loadFields) -join ',')
        }
        if($hasSchedule){$requiredFields+=',lod_triangles_saved'}
        foreach($field in $requiredFields.Split(',')){
            if($field -notin $columns){throw "Missing $field in $name"}
        }
        for($i=0;$i -lt $rows.Count;$i++){
            $r=$rows[$i];$dt=[double]$r.wall_ms
            if($dt -le 0 -or !($dt -lt 60000) -or [int]$r.sample -ne $i+1 -or $r.width -ne '1440' -or $r.height -ne '810' -or
               $r.render_edge -ne '864' -or $r.backend -ne $inputLock.backend){throw "Input or frame mismatch $name at $i"}
            $wall+=$dt
            if($monitor){Add-CourtTelemetry $monitor $r}
            if($dt -ge $limits.hitchMs){$hitches++}
            if($timed -and ([long]$r.target_bytes -le 0 -or [int]$r.denied -gt 0 -or [long]$r.texture_bytes -le 0 -or
                [long]$r.mesh_bytes -le 0 -or [int]$r.texture_uploads -gt 0 -or [int]$r.model_uploads -gt 0)){throw "Resource accounting failed $name at $i"}
            if($timed){
                Test-CourtNative $r $(if($i){$rows[$i-1]})
                $split=[double]$r.begin_ms+[double]$r.record_ms
                if(!([double]$r.begin_ms -ge 0 -and [double]$r.record_ms -ge 0 -and [math]::Abs($split-[double]$r.render_cpu_ms) -le .003)){
                    throw "Recording interval mismatch $name at $i"
                }
                $cpu=[double]$r.update_ms+[double]$r.render_cpu_ms+[double]$r.present_ms
                if(!([math]::Abs($cpu-$dt) -le .003) -or $r.denied -ne '0' -or $r.texture_uploads -ne '0' -or $r.model_uploads -ne '0'){
                    throw "CPU timing or residency mismatch $name at $i"
                }
            }
            if($hasWork){
                foreach($field in ($workFields+$loadFields)){
                    if($r.$field -notmatch '^[0-9]+$'){throw "Invalid CPU work counter $field in $name at $i"}
                }
                if($r.asset_wait_ms -notmatch '^[0-9]+(?:\.[0-9]+)?$' -or !([double]$r.asset_wait_ms -lt [double]::PositiveInfinity) -or
                   [long]$r.cull_rejected -gt [long]$r.cull_candidates){
                    throw "Invalid streaming or culling sample in $name at $i"
                }
            }
            if($hasSchedule -and ([long]$r.worker_lists -gt [long]$r.command_lists -or [long]$r.lod_reduced -gt [long]$r.lod_tests)){
                throw "Invalid scheduling counters in $name at $i"
            }
            if($r.gpu_frame -eq '0'){continue}
            if([long]$r.gpu_frame -ne $i+37 -or $r.resolve_edge -ne '1248' -or $r.ao_samples -ne '8' -or
               !([double]$r.gpu_ms -gt 0 -and [double]$r.gpu_ms -lt 60000) -or [long]$r.triangles -le 0 -or [long]$r.shadows -le 0){
                throw "GPU sample mismatch $name at $i"
            }
            if(!$hasBatch){
                # Immutable pre-batching builds submit every logical draw.
                $r | Add-Member -NotePropertyMembers @{merged_draws=0;merged_shadows=0}
            }
            if(!$hasSchedule){$r | Add-Member -NotePropertyMembers @{lod_triangles_saved=0}}
            foreach($field in $drawFields){
                if($r.$field -notmatch '^[0-9]+$'){throw "Invalid GPU counter $field in $name at $i"}
            }
            if([long]$r.shadows -gt [long]$r.draws -or [long]$r.merged_shadows -gt [long]$r.merged_draws){
                throw "Invalid shadow draw breakdown $name at $i"
            }
            # Even with ExecuteIndirect and different command list boundaries,
            # restore logical work before comparing each pair on the fixed route.
            $logicalTriangles=[long]$r.triangles+[long]$r.lod_triangles_saved
            $logicalDraws=[long]$r.draws+[long]$r.merged_draws
            $logicalShadows=[long]$r.shadows+[long]$r.merged_shadows
            $signature="$logicalTriangles/$logicalDraws/$logicalShadows/$($r.history_frames)"
            if($inputLock.geometry.ContainsKey($i) -and $inputLock.geometry[$i] -ne $signature){
                throw "Geometry or history mismatch $name at $i"
            }
            $inputLock.geometry[$i]=$signature
            $inputLock.coverage[$i]=[int]$inputLock.coverage[$i] -bor $(if($timed){2}else{1})
            if($timed){
                $sum=0
                foreach($field in 'prepare_gpu_ms','shadow_gpu_ms','world_gpu_ms','post_gpu_ms'){
                    if(!([double]$r.$field -ge 0)){throw "Missing GPU boundary $field at $i"}
                    $sum+=[double]$r.$field
                }
                if([math]::Abs($sum-[double]$r.spatial_ms) -gt .003){throw "GPU stage mismatch $name at $i"}
                $world=0
                foreach($sub in 'solid_ms','visibility_ms','foliage_ms','overlay_ms'){
                    if($r.$sub -notmatch '^[0-9]+(?:\.[0-9]+)?$'){throw "Invalid scene subpass $sub"}
                    $world+=[double]$r.$sub
                }
                if([math]::Abs($world-[double]$r.world_gpu_ms) -gt .003){throw "Scene GPU stage mismatch $name at $i"}
            }
            $gpu+=$r
        }
        if($gpu.Count/$rows.Count -lt $limits.minGpuCoverage){throw "Insufficient GPU timings $name"}
        $pacing=Get-CourtPacing $wall
        $frameTimes[$name]=$wall
        $metrics=[ordered]@{
            name=$name;frames=$wall.Count;validGpu=$gpu.Count
            met60=$pacing.met60;budget60=$pacing.budget60;overBudgetStreak=$pacing.overBudgetStreak
            frameMax=$pacing.frameMax;low1Fps=$pacing.low1Fps;hitchCount=$hitches
            hitchBursts=$pacing.hitchBursts;hitchBurstFrames=$pacing.hitchBurstFrames;longestHitch=$pacing.longestHitch
            fps=1000/($wall|Measure-Object -Average).Average
            frameP50=Get-CourtQuantile $wall 0.5
            frameP95=Get-CourtQuantile $wall 0.95
            frameP99=Get-CourtQuantile $wall 0.99
            gpuP50=Get-CourtQuantile $gpu.gpu_ms 0.5
            gpuP95=Get-CourtQuantile $gpu.gpu_ms 0.95
            hitches=$hitches/$wall.Count;privateMiB=$privateMax/1MB;workingMiB=$workingMax/1MB
        }
        foreach($field in $drawFields){
            $metrics[$field+'_p50']=Get-CourtQuantile $gpu.$field 0.5
            $metrics[$field+'_total']=($gpu|Measure-Object -Property $field -Sum).Sum
        }
        if($hasWork){
            foreach($field in $workFields){
                $metrics[$field+'_p50']=Get-CourtQuantile $rows.$field 0.5
                $metrics[$field+'_total']=($rows|Measure-Object -Property $field -Sum).Sum
            }
            # These are session totals, not the work executed on each frame.
            foreach($field in $loadFields){$metrics[$field]=[long]$rows[-1].$field}
            $metrics.asset_wait_ms=[double]$rows[-1].asset_wait_ms
        }
        # 3.7 and newer references already record per-stage timings. Keep
        # older trace formats usable without inventing zero-time samples.
        $stages='prepare_gpu_ms','shadow_gpu_ms','world_gpu_ms','post_gpu_ms','render_cpu_ms','present_ms','update_ms','texture_uploads','model_uploads','evictions'
        if($timed -or !@($stages | Where-Object {$_ -notin $columns}).Count){
            foreach($field in 'prepare_gpu_ms','shadow_gpu_ms','world_gpu_ms','post_gpu_ms'){
                $metrics[$field]=Get-CourtQuantile $gpu.$field 0.5
                $metrics[$field+'_p95']=Get-CourtQuantile $gpu.$field 0.95
            }
            foreach($field in 'render_cpu_ms','present_ms','update_ms'){
                $metrics[$field]=Get-CourtQuantile $rows.$field 0.5
                $metrics[$field+'_p95']=Get-CourtQuantile $rows.$field 0.95
            }
            if('solid_ms' -in $columns){
                foreach($field in 'solid_ms','visibility_ms','foliage_ms','overlay_ms'){
                    $metrics[$field]=Get-CourtQuantile $gpu.$field 0.5
                    $metrics[$field+'_p95']=Get-CourtQuantile $gpu.$field 0.95
                }
            }
            if('begin_ms' -in $columns -and 'record_ms' -in $columns){
                foreach($field in 'begin_ms','record_ms'){
                    $metrics[$field]=Get-CourtQuantile $rows.$field 0.5
                    $metrics[$field+'_p95']=Get-CourtQuantile $rows.$field 0.95
                }
            }
            foreach($field in 'texture_uploads','model_uploads','evictions'){
                $metrics[$field]=($rows|Measure-Object -Property $field -Sum).Sum
            }
        }
        if($timed){
            $slowFrames=@($rows|Where-Object {[double]$_.wall_ms -ge $limits.hitchMs})
            foreach($key in ($dxTiming+@('begin_ms','record_ms','present_ms','wall_ms'))){
                $metrics['hitch_'+$key+'_sum']=if($hitches){($slowFrames|Measure-Object -Property $key -Sum).Sum}else{0}
            }
        }
        $metrics.logical_draws=$metrics.draws_total+$metrics.merged_draws_total
        $metrics.logical_shadows=$metrics.shadows_total+$metrics.merged_shadows_total
        if($timed -or 'fence_ms' -in $columns){Add-CourtNativeMetrics $metrics $rows}
        $metrics.telemetry=Get-CourtTelemetry $monitor
        return [pscustomobject]$metrics
    }
    function Measure-CourtSoak([string]$dir,[int]$seconds,[string]$backend,[string]$role='candidate'){
        $isReference=$role -eq 'reference'
        $path=if($isReference){$reference}else{$candidate}
        $sha=if($isReference){$hashA}else{$hashB}
        $mismatches=0
        # Process the CSV only after the player quits. Keep just the numeric
        # samples in memory, even for a thirty-minute trace with 70+ columns.
        $all=[Collections.Generic.List[double]]::new()
        $gpu=[Collections.Generic.List[double]]::new()
        $window=[Collections.Generic.List[double]]::new()
        $windows=[Collections.Generic.List[object]]::new()
        $slow=[ordered]@{frames=0;wall_ms=0.0;begin_ms=0.0;record_ms=0.0;present_ms=0.0;fence_ms=0.0;acquire_ms=0.0;allocator_ms=0.0}
        $stats=[ordered]@{}
        $fields=$dxTiming+$dxCounters
        $columns=[pscustomobject]@{}
        foreach($key in $fields){$columns|Add-Member -NotePropertyName $key -NotePropertyValue ([Collections.Generic.List[double]]::new())}
        $elapsed=0.0;$start=0.0;$previous=$null;$monitor=$null
        $finishWindow={
            $series=Get-CourtSeries $window.ToArray()
            $series | Add-Member -NotePropertyMembers @{
                startSeconds=($start/1000);endSeconds=($elapsed/1000)
                firstFrame=($all.Count-$window.Count+1);lastFrame=$all.Count
            }
            if($monitor){
                foreach($k in $healthColumns){
                    $mean=if($monitor.counts[$k]){$monitor.sums[$k]/$monitor.counts[$k]}
                    $series|Add-Member -NotePropertyName $k -NotePropertyValue $mean
                }
                $monitor.sums.Clear();$monitor.counts.Clear()
            }
            $windows.Add($series);$window.Clear()
        }
        Import-Csv -LiteralPath (Join-Path $dir '.codex/qa/walk.csv')|ForEach-Object {
            $r=$_;$i=$all.Count+1;$dt=[double]$r.wall_ms
            if(!$backend){$backend=$r.backend}
            if([int]$r.sample -ne $i -or !($dt -gt 0 -and $dt -lt 60000) -or
               $r.backend -ne $backend -or $r.backend -notin '11','12' -or
               $r.width -ne '1440' -or $r.height -ne '810' -or $r.render_edge -ne '864'){
                throw "Soak frame mismatch at $i"
            }
            Test-CourtNative $r $previous
            if(!$previous){$monitor=New-CourtTelemetry $r}
            if($monitor){Add-CourtTelemetry $monitor $r}
            $previous=$r
            foreach($field in 'begin_ms','record_ms','update_ms','render_cpu_ms','present_ms'){
                if($r.$field -notmatch '^[0-9]+(?:\.[0-9]+)?$'){throw "Invalid soak timing $field at $i"}
            }
            if([math]::Abs([double]$r.begin_ms+[double]$r.record_ms-[double]$r.render_cpu_ms) -gt .003 -or
               [math]::Abs([double]$r.update_ms+[double]$r.render_cpu_ms+[double]$r.present_ms-$dt) -gt .003 -or
               $r.denied -ne '0' -or [long]$r.texture_bytes -le 0 -or [long]$r.mesh_bytes -le 0 -or [long]$r.target_bytes -le 0){
                throw "Soak timing or residency mismatch at $i"
            }
            if($r.gpu_frame -ne '0'){
                if([long]$r.gpu_frame -ne $i+36 -or $r.resolve_edge -ne '1248' -or $r.ao_samples -ne '8' -or
                   [long]$r.triangles -le 0 -or !([double]$r.gpu_ms -gt 0 -and [double]$r.gpu_ms -lt 60000)){
                    throw "Soak GPU sample mismatch at $i"
                }
                # Compare the logical workload across loops and binaries even
                # when the faster build records more loops in the same duration.
                $position=($i+36)%230
                $shape=([long]$r.triangles+[long]$r.lod_triangles_saved),([long]$r.draws+[long]$r.merged_draws),([long]$r.shadows+[long]$r.merged_shadows),$r.history_frames -join '/'
                if(!$soakGeometry.ContainsKey($position)){$soakGeometry[$position]=$shape}
                elseif($soakGeometry[$position] -ne $shape){++$mismatches}
                $gpu.Add([double]$r.gpu_ms)
            }
            if($dt -ge $limits.hitchMs){
                ++$slow.frames
                foreach($key in 'wall_ms','begin_ms','record_ms','present_ms','fence_ms','acquire_ms','allocator_ms'){$slow.$key+=[double]$r.$key}
            }
            foreach($key in $fields){$columns.$key.Add([double]$r.$key)}
            $all.Add($dt);$window.Add($dt);$elapsed+=$dt
            if($elapsed-$start -ge 10000){& $finishWindow;$start=$elapsed}
        }
        if($window.Count){& $finishWindow}
        # Wall times are recorded with four decimal places. The timer in the
        # executable uses unrounded durations, so allow only CSV roundoff.
        if(!$all.Count -or $elapsed+.00005*$all.Count -lt 1000*$seconds){throw "Soak ended early ($elapsed ms)"}
        if($gpu.Count -lt $limits.minGpuCoverage*$all.Count){throw 'Insufficient soak GPU coverage'}
        $memory=@(Import-Csv -LiteralPath (Join-Path $dir 'process.csv'))
        $end=[long]$memory[-1].elapsed_ms
        if($end+500 -lt $elapsed){throw 'Soak process and frame clocks disagree'}
        # Use broad interior windows to exclude startup and final CSV writes.
        $early=@(foreach($v in $memory){if([long]$v.elapsed_ms -ge .2*$end -and [long]$v.elapsed_ms -lt .4*$end){[long]$v.private_bytes}})
        $late=@(foreach($v in $memory){if([long]$v.elapsed_ms -ge .7*$end -and [long]$v.elapsed_ms -lt .9*$end){[long]$v.private_bytes}})
        $before=(Get-CourtQuantile $early .5)/1MB
        $after=(Get-CourtQuantile $late .5)/1MB
        Add-CourtNativeMetrics $stats $columns
        foreach($key in @($slow.Keys)){if($key -ne 'frames' -and $slow.frames){$slow.$key/=$slow.frames}}
        $series=Get-CourtSeries $all.ToArray()
        $telemetry=Get-CourtTelemetry $monitor
        $tier=Get-CourtTier $GpuTier $telemetry $series $all.ToArray()
        $gates=@(Test-CourtStability $series)
        $failures=@($gates|Where-Object {!$_.passed}|ForEach-Object {$_.metric})
        $issues=@(
            if($mismatches){'logical workload'}
            if(($all.Count+36)%230){'incomplete loop'}
            if((Get-FileHash -LiteralPath $path).Hash -ne $sha){'player changed'}
        )
        [pscustomobject]@{
            schema=3;tier=$tier;tierPassed=$(if(!$issues.Count){$tier.passed})
            targetSeconds=$seconds;backend=$backend;warmup=36;cycleFrames=230
            role=$role;gates=$gates;failures=$failures;traceFailures=$issues;workloadMismatches=$mismatches
            stabilityPassed=(!$failures.Count);stable60=Test-Court60 $series;passed=(!$failures.Count -and !$issues.Count -and ($isReference -or $tier.passed))
            cycles=[Math]::Floor(($all.Count+36)/230);extraFrames=($all.Count+36)%230
            version=(Get-Item -LiteralPath $path).VersionInfo.ProductVersion;sha256=$sha;sceneSha=$payload
            series=$series;windows=$windows.ToArray()
            validGpu=$gpu.Count;gpuP50=Get-CourtQuantile $gpu.ToArray() .5;gpuP95=Get-CourtQuantile $gpu.ToArray() .95
            native=$stats;hitchMeans=$slow;telemetry=$telemetry
            privateMiB=($memory|Measure-Object private_bytes -Maximum).Maximum/1MB
            workingMiB=($memory|Measure-Object working_bytes -Maximum).Maximum/1MB
            earlyMiB=$before;lateMiB=$after;driftMiB=$after-$before
        }
    }
    $sensorScript=@'
function renderTier(t,m,invalid,baseline){
 const labels={Integrated:"统一内存档",Discrete:"独显档",High:"高性能档"};
 const name=key=>labels[key]||"未识别";
 const rows=el("tiers");
 if(!t){el("tierStatus").textContent="未取得完整长测数据。";return}
 const mem=m?.gpu_dedicated_mib;
 const desc="实际设备 "+name(t.detected)+(mem?"，专用显存 "+fmt(mem.first)+" MiB":"")+
  "。"+(t.requested==="Auto"?"自动选择":"手动指定")+"的验收标准为"+name(t.selected)+"。";
 el("tierStatus").textContent=desc+(invalid?"记录异常，判定无效。":baseline?"基准版仅作对照。":!t.selected?"自动判档需要显存架构数据，未通过。":"档位验收"+(t.passed?"通过。":"未通过。"));
 for(const [key,p] of Object.entries(t.profiles)){
  const tr=rows.insertRow(),selected=key===t.selected;
  const status=!selected?"未评估":invalid?"记录异常":baseline?"基准对照":t.passed?"通过":"未通过";
  if(selected)tr.style.color=t.passed&&!invalid?"#89dcc3":"#edbc85";
  const values=[name(key),"≥ "+p.fps,p.budgetFps+" FPS · ≥ "+fmt(p.coverage*100)+"%","≤ "+fmt(p.maxP99),"≥ "+p.low1,status];
  for(const v of values)tr.insertCell().textContent=v;
 }
 const names={budgetCoverage:"帧预算达标率",fps:"平均 FPS",frameP99:"P99",low1Fps:"1% Low"};
 el("tierChecks").textContent=t.gates.map(g=>names[g.metric]+" "+(g.metric==="budgetCoverage"?fmt(g.actual*100)+"%":fmt(g.actual))+(g.passed?"":"（超限）")).join("　");
}
function describeMonitor(m){
 if(!m)return "此版本没有记录调度与传感器数据。";
 const range=(v,unit)=>v?fmt(v.p50)+" "+unit+"（"+fmt(v.min)+"–"+fmt(v.max)+"）":"未采到";
 const memory=v=>v?fmt(v/1048576)+" MiB":"—";
 const id=[m.vendor,m.device].map(x=>x?x.toString(16).padStart(4,"0"):"—").join(" / ");
 let lines=["GPU 厂商与设备编号 "+id+"，独立采样 "+m.polls+" 次。以下显示各指标的中位数和范围，重复采样序号只计算一次。",
  "系统最忙引擎 "+range(m.gpu_busy_pct,"%")+"　游戏进程 "+range(m.gpu_process_pct,"%")+"　时钟 "+range(m.gpu_clock_mhz,"MHz")+"　温度 "+range(m.gpu_temp_c,"℃")+"。",
  "本地显存用量 "+range(m.local_used_mib,"MiB")+"，预算 "+range(m.local_budget_mib,"MiB")+"。非本地用量 "+range(m.nonlocal_used_mib,"MiB")+"，预算 "+range(m.nonlocal_budget_mib,"MiB")+"。"];
 if(m.queue_limit&&m.queue_changes&&m.queue_after&&m.native_resident_bytes&&m.texture_reuse&&m.texture_imports)lines.push("按提交帧统计，队列上限 "+m.queue_limit.min+"–"+m.queue_limit.max+" 帧，调整 "+(m.queue_changes.last-m.queue_changes.first)+" 次，等待后积压峰值 "+m.queue_after.max+" 帧。原生常驻峰值 "+memory(m.native_resident_bytes.max)+"，纹理复用 "+m.texture_reuse.sum+" 次，导入 "+m.texture_imports.sum+" 次。");
 if(m.prepass_draws){
  const sum=k=>m[k]?m[k].sum.toLocaleString("zh-CN"):"—";
  lines.push("长测合计　深度预通过 "+sum("prepass_draws")+" 次，"+sum("prepass_triangles")+" 个三角形，提前深度测试 "+sum("early_draws")+" 次。VRS 层级 "+(m.vrs_tier?.first??"—")+"，可变速率绘制 "+sum("vrs_draws")+" 次。");
  lines.push("间接材质绑定 "+sum("gpu_materials")+" 次，构建描述符表 "+sum("material_tables")+" 次，复用 "+sum("table_reuse")+" 次，资源池命中 "+sum("pool_hits")+" 次，池内峰值 "+memory(m.pool_bytes?.max)+"。");
 }
 if(m.prediction_ms)lines.push("预测 GPU 帧时中位数 "+fmt(m.prediction_ms.p50)+" ms，P95 为 "+fmt(m.prediction_ms.p95)+" ms。");
 if(m.resolution_changes)lines.push("测量期间分辨率调整 "+(m.resolution_changes.last-m.resolution_changes.first)+" 次。");
 lines.push("采样龄期按有效帧统计，P95 为 "+(m.gpu_age_ms?fmt(m.gpu_age_ms.p95)+" ms":"—")+"。系统负载包括其他进程，缺测值不按零计算。");
 return lines.join("\n");
}
'@
    function Write-CourtSoak([string]$dir,$result){
        $result.windows | Export-Csv -LiteralPath (Join-Path $dir 'windows.csv') -NoTypeInformation -Encoding utf8
        $json=$result|ConvertTo-Json -Depth 6
        $json | Set-Content -LiteralPath (Join-Path $dir 'report.json') -Encoding utf8
        $page=@'
<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>暮光石庭 · 持续压力测试</title>
<style>
*{box-sizing:border-box}body{max-width:1120px;margin:auto;background:#101718;color:#ecf1ed;padding:24px;font:15px/1.65 "Segoe UI","Microsoft YaHei",sans-serif;font-variant-numeric:tabular-nums}
header,footer{display:flex;justify-content:space-between;flex-wrap:wrap;gap:12px;margin:16px 0;padding:12px 0;border-bottom:1px solid #344142}
p,header,footer{color:#b6c7c4}a{color:#89dcc3}h1{font-size:34px}h2{font-size:21px;margin:28px 0 8px}#summary{display:grid;grid-template-columns:repeat(auto-fit,minmax(195px,1fr));gap:8px}
#summary div{background:#1a2b2b;padding:15px;border-radius:6px}b{display:block;color:#90ddcb;font-size:27px}section{overflow:auto}table{width:100%;border-collapse:collapse;text-align:right;white-space:nowrap}td,th{padding:9px 7px;font-weight:400;border-bottom:1px solid #334446}th{color:#b6c7c4}td:first-child,th:first-child{text-align:left}td:last-child{background:#192524;min-width:115px}i{display:block;height:7px;background:#87d8bb}tr:hover{background:#223232}@media(max-width:570px){body{padding:12px}}
</style>
<header>FUYA ENGINE　/　持续压力测试<span id="meta"></span></header>
<h1>暮光石庭</h1><div id="summary"></div><p id="route"></p>
<h2>稳定性门槛</h2>
<p id="absolute"></p><p>帧时间 P99 不高于 33.33 ms，1% Low 至少 30 FPS，不能出现连续两帧或更多帧达到 50 ms。稳定 60 FPS 单独评估，要求至少 99% 帧用时不超过 1/60 秒且 1% Low 至少 60 FPS。</p>
<h2>硬件档位 · 持续运行</h2>
<p id="tierStatus"></p>
<section class="scroll"><table><thead><tr><th>验收标准</th><th>平均 FPS</th><th>帧预算与达标率</th><th>P99 · ms</th><th>1% Low · FPS</th><th>本次判定</th></tr></thead><tbody id="tiers"></tbody></table></section>
<p id="tierChecks"></p>
<p>自动模式按渲染设备的显存架构分档。统一内存使用第一档，非统一内存按专用显存低于 8 GiB 或至少 8 GiB 分为后两档。分档是项目验收标准。手动选择只切换门槛，测试画质和实际设备保持不变。未评估的档位没有实测结论。候选版长测还须通过通用稳定性门槛。</p>
<h2>连续帧表现</h2><p id="pacing"></p><p id="gpu"></p><p id="slow"></p>
<h2>资源与命令调度</h2><p id="memory"></p><p id="cache"></p><p id="native"></p>
<h2>运行状态</h2><p id="sensors" style="white-space:pre-line"></p>
<h2>按时间分段</h2>
<p>每段统计至少 10 秒，末段保留所有剩余帧。单帧达到 50 ms 计为卡顿。每段独立统计连卡，跨段连卡以全程为准。监测数值为该段新采样的均值。右侧条形显示用时不超过 1/60 秒的帧占比。</p>
<section><table><thead><tr><th>时间 · 秒</th><th>帧数</th><th>FPS</th><th>1% Low</th><th>P50 · ms</th><th>P95 · ms</th><th>P99 · ms</th><th>最慢帧 · ms</th><th>卡顿帧</th><th>连卡段</th><th>最长连卡</th><th>系统 GPU %</th><th>进程 GPU %</th><th>时钟 MHz</th><th>温度 ℃</th><th>达标率</th><th>0% — 100%</th></tr></thead><tbody id="windows"></tbody></table></section>
<footer><span id="sha"></span><a href="report.json">完整指标</a><a href="windows.csv">分段数据</a><a href=".codex/qa/walk.csv">原始帧时</a><a href="process.csv">进程内存</a></footer>
<script>
const d=__DATA__,n=d.native,s=d.series,h=d.hitchMeans,fmt=v=>Number(v).toFixed(2),pct=v=>fmt(v*100)+"%",el=id=>document.getElementById(id);
__SENSOR_JS__
const role=d.role==="reference"?"基准版":"候选版";
el("sensors").textContent=describeMonitor(d.telemetry);
renderTier(d.tier,d.telemetry,d.traceFailures.length,d.role==="reference");
el("absolute").textContent=d.traceFailures.length?"记录异常，判定无效。"+d.traceFailures.join("、"):
 "长测稳定性"+(d.stabilityPassed?"通过":"未通过")+"　·　稳定 60 FPS "+(d.stable60?"达到":"未达到")+"。"+(d.role==="reference"?"基准版仅作对照。":"");
el("absolute").style.color=d.passed?"#89dcc3":"#edbc85";
el("meta").textContent=role+"　/　"+d.version+"　/　Direct3D "+d.backend+"　/　1440 × 810";
for(const [label,value] of [["平均 FPS",fmt(s.fps)],["达到 60 FPS 预算",pct(s.budget60)],["帧 P95",fmt(s.frameP95)+" ms"],["卡顿比例",pct(s.hitches)]]){
 let box=document.createElement("div"),num=document.createElement("b");num.textContent=value;box.append(label,num);el("summary").append(box);
}
el("route").textContent=role+"在单个进程中运行。首次预热 "+d.warmup+" 帧后连续记录 "+s.frames+" 帧，实际时长 "+fmt(s.seconds)+" 秒。每 "+d.cycleFrames+" 帧循环路线，切换期间也计时。按预热和计时记录共 "+d.cycles+" 轮，额外 "+d.extraFrames+" 帧。短程配对结果单独统计。";
el("pacing").textContent="1% Low "+fmt(s.low1Fps)+" FPS，帧 P99 为 "+fmt(s.frameP99)+" ms，最慢帧 "+fmt(s.frameMax)+" ms。连续超出目标预算最长 "+s.overBudgetStreak+" 帧。连卡 "+s.hitchBursts+" 段，合计 "+s.hitchBurstFrames+" 帧，最长 "+s.longestHitch+" 帧。";
el("gpu").textContent="有效 GPU 时间戳 "+d.validGpu+" 帧。GPU 中位数 "+fmt(d.gpuP50)+" ms，P95 为 "+fmt(d.gpuP95)+" ms。CPU 等待图形栅栏的 P95 为 "+fmt(n.fence_ms_p95)+" ms，最大 "+fmt(n.fence_ms_max)+" ms。";
el("slow").textContent=h.frames?h.frames+" 个卡顿帧平均耗时 "+fmt(h.wall_ms)+" ms。帧开始 "+fmt(h.begin_ms)+" ms，录制和提交 "+fmt(h.record_ms)+" ms，呈现 "+fmt(h.present_ms)+" ms。单独记录的栅栏等待、资源获取和分配器重置分别为 "+fmt(h.fence_ms)+"、"+fmt(h.acquire_ms)+" 和 "+fmt(h.allocator_ms)+" ms。":"没有达到 50 ms 的卡顿帧。";
el("memory").textContent="进程专用内存峰值 "+fmt(d.privateMiB)+" MiB。按进程运行时间的 20%–40% 和 70%–90% 两段取中位数，"+fmt(d.earlyMiB)+" → "+fmt(d.lateMiB)+" MiB，变化 "+fmt(d.driftMiB)+" MiB。";
el("cache").textContent="PSO 缓存从首个样本到末个样本，累计命中 "+n.pso_hits_first+" → "+n.pso_hits+"，累计未命中 "+n.pso_misses_first+" → "+n.pso_misses+"。";
el("native").textContent="队列深度峰值 "+n.queue_depth_max+"，原生绘制 "+n.native_draws_total+" 次，异步计算调度 "+n.async_dispatches_total+" 次，Hi-Z 最多 "+n.hiz_levels_max+" 层。";
el("sha").textContent="场景 SHA-256　"+d.sceneSha.slice(0,16)+"…";
for(const w of d.windows){
 let tr=el("windows").insertRow();
 for(const v of [fmt(w.startSeconds)+"–"+fmt(w.endSeconds),w.frames,fmt(w.fps),fmt(w.low1Fps),fmt(w.frameP50),fmt(w.frameP95),fmt(w.frameP99),fmt(w.frameMax),w.hitchCount,w.hitchBursts,w.longestHitch,...[w.gpu_busy_pct,w.gpu_process_pct,w.gpu_clock_mhz,w.gpu_temp_c].map(v=>v==null?"—":fmt(v)),pct(w.budget60)])tr.insertCell().textContent=v;
 let bar=document.createElement("i");bar.style.width=pct(w.budget60);tr.insertCell().append(bar);
}
</script></html>
'@
        $page.Replace('__SENSOR_JS__',$sensorScript).Replace('__DATA__',$json.Replace('<','\u003c'))|Set-Content -LiteralPath (Join-Path $dir 'index.html') -Encoding utf8
    }
    function Invoke-CourtSoak([string]$name,[string]$backend,[string]$role='candidate'){
        $dir=Join-Path $out $name
        $path=if($role -eq 'reference'){$reference}else{$candidate}
        Invoke-CourtRun $name "--soak-court=$SoakSeconds" $path
        $measured=Measure-CourtSoak $dir $SoakSeconds $backend $role
        Write-CourtSoak $dir $measured
        return $measured
    }
    $payload=[FuyaCourtMetricsV1]::Payload($candidate)
    $hashB=(Get-FileHash -LiteralPath $candidate).Hash
    if($soakOnly){
        $soak=Invoke-CourtSoak '.' ''
        $soak.series|Format-List
        if($soak.traceFailures.Count){throw ('Invalid soak trace: '+($soak.traceFailures -join ', '))}
        if(!$soak.stabilityPassed){throw ('Soak stability gate failed: '+($soak.failures -join ', '))}
        if(!$soak.tierPassed){throw ('Soak GPU tier failed: '+($soak.tier.failures -join ', '))}
        return
    }
    if($payload -ne [FuyaCourtMetricsV1]::Payload($reference)){throw 'Different scene payloads. Export both players from the same scene revision.'}
    $hashA=(Get-FileHash -LiteralPath $reference).Hash
    if($hashA -eq $hashB){throw 'Provide two distinct builds'}
    $frameTimes=[ordered]@{}
    $inputLock=@{backend=$null;geometry=@{};coverage=@{}}
    $device=@(Get-CimInstance Win32_VideoController |Select-Object Name,DriverVersion)
    $runs=@()
    for($i=1;$i -le $Pairs;$i++){
        $order=if($i%2){'reference','candidate'}else{'candidate','reference'}
        foreach($versionName in $order){
            $path=if($versionName -eq 'reference'){$reference}else{$candidate}
            $runs+=Invoke-CourtRun "$versionName-$i" '--bench-court' $path
        }
    }
    $matched=@($inputLock.coverage.Values | Where-Object {$_ -eq 3}).Count
    Assert-CourtMetric ($matched/194 -ge $limits.minGpuCoverage) 'matching GPU frames'
    $summary=@{}
    foreach($versionName in 'reference','candidate'){
        $group=@($runs|Where-Object {$_.name -like "$versionName-*"})
        $metrics=[ordered]@{}
        foreach($field in $group[0].PSObject.Properties.Name){
            if($field -notin 'name','telemetry'){$metrics[$field]=Get-CourtQuantile $group.$field 0.5}
        }
        $summary[$versionName]=[pscustomobject]$metrics
    }
    $a=$summary['reference'];$b=$summary['candidate']
    foreach($field in 'frameP50','frameP95','gpuP95','privateMiB'){
        $limit=if($field -eq 'privateMiB'){$limits.privateRatio}else{$limits[$field+'Ratio']}
        Assert-CourtMetric ($b.$field -le $a.$field*$limit) $field
    }
    Assert-CourtMetric ($b.hitches -le $a.hitches+$limits.maxHitchIncrease) 'hitch rate'
    Invoke-CourtRun 'residency' '--stress-court' $candidate
    $cycles=@(Import-Csv -LiteralPath (Join-Path $out 'residency/.codex/qa/residency.csv'))
    if($cycles.Count -ne 6){throw 'Incomplete residency cycle'}
    for($k=0;$k -lt $cycles.Count;$k++){
        $cycle=$cycles[$k]
        if([int]$cycle.cycle -ne $k+1 -or [long]$cycle.private_bytes -le 0 -or [long]$cycle.working_bytes -le 0 -or
            [int]$cycle.scans -ne 1 -or [int]$cycle.reused_views -ne 11){throw "Invalid memory or stream sample at cycle $($k+1)"}
    }
    $growth=([long]$cycles[-1].private_bytes-[long]$cycles[1].private_bytes)/1MB
    Assert-CourtMetric ($growth -le $limits.maxGrowthMiB) 'private memory drift'
    foreach($field in 'material_bytes','mesh_bytes','texture_bytes','instance_bytes','target_bytes'){
        $last=[long]$cycles[-1].$field
        Assert-CourtMetric ($last -gt 0 -and $last -le [long]$cycles[1].$field) $field
    }
    Invoke-CourtRun 'quality-a' '--study-court' $reference
    Invoke-CourtRun 'quality-b' '--study-court' $candidate
    # Exercise the gameplay shaders as well as the inspection cameras.
    # Keep capture IO and scene transitions out of the timed processes.
    Invoke-CourtRun 'gameplay-a' '--smoke-gallery' $reference
    Invoke-CourtRun 'gameplay-b' '--smoke-gallery' $candidate
    $study='court-ao','court-flat','detail-ao','detail-flat','temporal','spatial'
    $capture=[ordered]@{economy=218;moving=240;actor=149;flowers=186}
    $quality=foreach($name in ($study+@($capture.Keys))){
        $route=if($name -in $study){'quality'}else{'gameplay'}
        $imageA=Join-Path $out "$route-a/.codex/qa/$name.png"
        $imageB=Join-Path $out "$route-b/.codex/qa/$name.png"
        $v=[FuyaCourtMetricsV1]::Compare($imageA,$imageB,1440,810)
        Assert-CourtMetric ($v[0] -ge $limits.ssimMin -and $v[1] -ge $limits.psnrMin -and $v[4] -le $limits.maxDelta8) "Image $name"
        [pscustomobject]@{name=$name;route=$route;frame=$capture[$name];ssim=$v[0];psnrDb=$(if($v[3]){$v[1]}else{'infinite'});mae=$v[2];changedPixels=$v[3];delta8Fraction=$v[4]}
    }
    # A miswired image comparator must not pass by comparing every input to itself.
    $control=Join-Path $out 'quality-a/.codex/qa/spatial.png'
    $negative=[FuyaCourtMetricsV1]::Compare($control,(Join-Path $out 'quality-a/.codex/qa/court-ao.png'),1440,810)
    Assert-CourtMetric ($negative[0] -lt $limits.ssimMin -and $negative[4] -gt $limits.maxDelta8) 'Image negative control'
    # Run the frozen reference first. A failed baseline stability check is
    # informative only. A corrupt trace on either side blocks the comparison.
    $soak=$null;$referenceSoak=$null
    foreach($role in 'reference','candidate'){
        $dir=if($role -eq 'reference'){'reference-soak'}else{'soak'}
        Write-Output "Soak for at least $SoakSeconds seconds: $out/$dir"
        try{
            $longRun=Invoke-CourtSoak $dir $inputLock.backend $role
            if($role -eq 'reference'){$referenceSoak=$longRun}else{$soak=$longRun}
            foreach($issue in $longRun.traceFailures){$traceFailures.Add("$dir $issue")}
            $longRun.series|Format-List
        }catch{
            $traceFailures.Add("$dir trace")
            $_.Exception.Message|Set-Content -LiteralPath (Join-Path $out "$dir-error.log") -Encoding utf8
            Write-Warning $_.Exception.Message
        }
    }
    if((Get-FileHash -LiteralPath $candidate).Hash -ne $hashB -or (Get-FileHash -LiteralPath $reference).Hash -ne $hashA){$traceFailures.Add('player changed')}
    $adapters=@(foreach($item in ($runs+@($referenceSoak,$soak))){if($item.telemetry){$item.telemetry}})
    if(!(Test-CourtAdapter $adapters)){$traceFailures.Add('adapter mismatch')}
    $pooled=Get-CourtPairs $runs $frameTimes $Pairs
    $gates=@(
        Compare-CourtTail 'short' $pooled.reference $pooled.candidate
        if(!$traceFailures.Count){Compare-CourtTail 'long' $referenceSoak.series $soak.series}
        if($soak){$soak.gates}
    )
    foreach($g in $gates){
        if(!$g.passed -and $g.scope -ne 'absolute'){$errors.Add($g.scope+'.'+$g.metric)}
    }
    $regressionFailures=$errors.ToArray()
    if($soak){
        foreach($key in $soak.failures){$errors.Add("absolute.$key")}
        foreach($key in $soak.tier.failures){$errors.Add("tier.$key")}
    }
    foreach($issue in $traceFailures){$errors.Add($issue)}
    $valid=(!$traceFailures.Count)
    $report=[ordered]@{
        referenceVersion=(Get-Item -LiteralPath $reference).VersionInfo.ProductVersion
        candidateVersion=(Get-Item -LiteralPath $candidate).VersionInfo.ProductVersion
        schema=6;tier=$soak.tier;tierPassed=$(if($valid){$soak.tierPassed})
        pooled=$pooled;soak=$soak;referenceSoak=$referenceSoak;soakSeconds=$SoakSeconds;targetFps=60;frameTimes=$frameTimes
        gates=$gates;traceFailures=$traceFailures.ToArray();regressionFailures=$regressionFailures
        regressionPassed=$(if($valid){!$regressionFailures.Count})
        stabilityPassed=$(if($valid){$soak.stabilityPassed})
        stable60=$(if($valid){$soak.stable60 -and (Test-Court60 $pooled.candidate)})
        passed=($errors.Count -eq 0);failures=$errors.ToArray();limits=$limits
        reference=$reference;candidate=$candidate;referenceSha=$hashA;candidateSha=$hashB;sceneSha=$payload
        device=$device;backend=$inputLock.backend;warmup=36;width=1440;height=810;renderEdge=864;resolveEdge=1248;aoSamples=8
        matchedInputs=$matched;pairs=$Pairs;summary=$summary;runs=$runs;quality=$quality;controlSsim=$negative[0];growthMiB=$growth;cycles=$cycles
    }
    $report |ConvertTo-Json -Depth 7 | Set-Content -LiteralPath (Join-Path $out 'report.json') -Encoding utf8
    $runs | Select-Object -Property @($runs[1].PSObject.Properties.Name | Where-Object {$_ -ne 'telemetry'}) | Export-Csv -LiteralPath (Join-Path $out 'runs.csv') -NoTypeInformation -Encoding utf8
    $workColumns=@('name','frames','validGpu')+@(foreach($field in ($drawFields+$cpuFields+$scheduleFields)){$field+'_p50';$field+'_total'})+$loadFields+@('asset_wait_ms')
    $workColumns+=@('logical_draws','logical_shadows')+@(foreach($field in ($dxWork+$dxGauge)){$field+'_p50';$field+'_max'})+@(foreach($field in $dxWork){$field+'_total'})+$dxCache
    $runs | Select-Object -Property $workColumns | Export-Csv -LiteralPath (Join-Path $out 'work.csv') -NoTypeInformation -Encoding utf8
    # Frame submission metrics are independent of delayed GPU timestamps.
    # Preserve blanks for older builds that did not publish a counter.
    $renderRows=foreach($sample in ($runs+@($referenceSoak,$soak))){
        if(!$sample){continue}
        $stats=$sample.telemetry
        $row=[ordered]@{name=$sample.name;frames=$sample.frames;vendor=$stats.vendor;device=$stats.device}
        if($sample.role){$row.name=$sample.role+'-soak';$row.frames=$sample.series.frames}
        foreach($k in $capabilities){$row[$k]=$stats.$k.first}
        foreach($k in ($renderColumns+$predictionColumns)){
            $row[$k+'_p50']=$stats.$k.p50
            $row[$k+'_max']=$stats.$k.max
            if($k -in $renderColumns -and $k -ne 'pool_bytes'){$row[$k+'_total']=$stats.$k.sum}
        }
        [pscustomobject]$row
    }
    $renderRows | Export-Csv -LiteralPath (Join-Path $out 'render.csv') -NoTypeInformation -Encoding utf8
    $quality | Export-Csv -LiteralPath (Join-Path $out 'quality.csv') -NoTypeInformation -Encoding utf8
    # Use a small whitelist for inline data. File names and hardware strings
    # from the user's environment belong in the JSON, outside the script tag.
    $public=[ordered]@{
        passed=$report.passed;failed=$report.failures;summary=$report.summary;quality=$report.quality;cycles=$report.cycles
        pairs=$report.pairs;backend=$report.backend;scene=$report.sceneSha;runs=$report.runs
        frameTimes=$report.frameTimes;targetFps=$report.targetFps
        pooled=$pooled;soak=$soak.series;referenceSoak=$referenceSoak.series
        gates=$gates;traceFailures=$report.traceFailures;regressionPassed=$report.regressionPassed
        tier=$report.tier;tierPassed=$report.tierPassed
        stabilityPassed=$report.stabilityPassed;stable60=$report.stable60;telemetry=$soak.telemetry
        windows=@(foreach($w in $soak.windows){$w|Select-Object startSeconds,endSeconds,fps,hitchCount})
        referenceWindows=@(foreach($w in $referenceSoak.windows){$w|Select-Object startSeconds,endSeconds,fps,hitchCount})
        versions=@((Get-Item -LiteralPath $reference).VersionInfo.ProductVersion,(Get-Item -LiteralPath $candidate).VersionInfo.ProductVersion)
    } | ConvertTo-Json -Depth 7 -Compress
    $html=@'
<!doctype html>
<html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>暮光石庭 · Fuya Engine 渲染验收</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#101718;color:#ecf1ed;font:15px/1.65 "Segoe UI","Microsoft YaHei",sans-serif;font-variant-numeric:tabular-nums}
main{max-width:1140px;margin:auto;padding:30px}header,nav,footer,.line{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}
header{border-bottom:1px solid #344142;padding:0 0 18px}b{font-weight:600}small,footer,p{color:#adbcba}a,.new{color:#89dcc3}a{text-decoration:underline;text-underline-offset:4px}a:hover{color:white}
h1{font:600 clamp(26px,4vw,44px)/1.2 "Microsoft YaHei";margin:30px 0 10px}h2{font-size:21px;margin:32px 0 12px}
#verdict{font-weight:600;border:1px solid currentColor;border-radius:5px;padding:3px 11px}
.old{color:#edbc85}button{border:1px solid #465555;background:transparent;color:inherit;padding:6px 13px;border-radius:6px;cursor:pointer;font:inherit}
#shots{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:8px}
#work td:nth-child(2){color:#edbc85}#work td:nth-child(3){color:#89dcc3}
#assetWork{padding:14px 18px;border-left:3px solid #84cdb7;background:#162123;color:#d9ede9}
@media(max-width:700px){#shots{grid-template-columns:repeat(2,minmax(0,1fr))}}
button[aria-pressed=true]{background:#b5e9d6;color:#142422;border-color:#b5e9d6}
figure{aspect-ratio:16/9;position:relative;margin:14px 0;overflow:hidden;background:#070c10;border-radius:8px}
img{display:block;width:100%;position:absolute;inset:0}
#lhs{clip-path:inset(0 50% 0 0)}#split{position:absolute;top:0;bottom:0;left:50%;width:2px;background:white;box-shadow:0 0 6px #000}
#split:after{content:'↔';position:absolute;top:50%;background:white;transform:translate(-50%,-50%);padding:4px;width:27px;text-align:center;color:#101718;border-radius:50%;font-size:17px}
figure input{position:absolute;inset:0;width:100%;height:100%;opacity:0;cursor:ew-resize;margin:0}figure:focus-within{outline:2px solid #89dcc3}
.cols{display:grid;grid-template-columns:minmax(0,1.2fr) minmax(0,1fr);gap:32px}
#pairs{justify-content:flex-start;margin:12px 0}
#framePlot{margin:12px 0 4px}#cursor{width:100%;accent-color:#89dcc3;margin:0 0 8px;cursor:pointer}
#readout{font-variant-numeric:tabular-nums}#stages small{display:block;margin:6px 0 0;text-align:right}
#metrics td:nth-child(2){color:#edbc85}#metrics td:nth-child(3){color:#89dcc3}
table{width:100%;border-collapse:collapse;text-align:right;white-space:nowrap}th,td{padding:10px 6px;border-bottom:1px solid #324140;font-weight:400}th{font-size:13px;color:#a8bab7}td:first-child,th:first-child{text-align:left}td{font-family:Consolas,"Microsoft YaHei",monospace}
#stages div{margin-top:13px}#stages i.old{background:#edbc85;margin:4px 0}i{display:block;height:7px;border-radius:2px;background:#84cdb7}
.scroll{overflow:auto}svg{display:block;width:100%;background:#162123;border-radius:6px}footer{margin:32px 0 14px;padding:18px 0;border-top:1px solid #384545}
@media(max-width:850px){main{padding:16px}.cols{grid-template-columns:100%;gap:0}nav{justify-content:start;gap:6px}body{font-size:14px}button{padding:5px 8px}}
</style>
<main>
<header><b>FUYA ENGINE &nbsp; / &nbsp; 渲染验收</b><span id="verdict"></span></header>
<h1>暮光石庭</h1><p id="intro"></p><p id="status"></p><p class="old" id="failed" hidden></p>
<div class="scroll"><table><thead><tr><th>测试</th><th>秒</th><th>帧数</th><th>FPS</th><th>P99 · ms</th><th>1% Low</th><th>卡顿帧</th><th>连卡段</th><th>连卡帧</th><th>最长连卡</th><th>60 帧达标率</th></tr></thead><tbody id="tail"></tbody></table></div>
<p>连续两帧及以上各耗时至少 50 ms 计为一段连卡。所有短测按总帧数与总时长合并，进程之间分开计段。1% Low 取最慢 1% 帧的平均耗时再换算帧率。</p>
<details><summary style="cursor:pointer;color:#89dcc3">查看每项强制门槛</summary><p>短测和长测分别要求 P99 增幅不超过 10%，1% Low 降幅不超过 10%，每千帧连卡段数、连卡帧数和最长连卡帧数不增长。候选版长测还须满足绝对门槛。以未舍入数值为准。</p>
<div class="scroll"><table><thead><tr><th>范围</th><th>指标</th><th>基准值</th><th>候选值</th><th>合格条件</th><th>结果</th></tr></thead><tbody id="gates"></tbody></table></div>
<p>稳定 60 FPS 的独立目标要求候选版合并短测与长测均有至少 99% 的帧耗时不超过 1/60 秒，且 1% Low 至少 60 FPS。</p></details>
<h2>硬件档位 · 持续运行</h2>
<p id="tierStatus"></p>
<section class="scroll"><table><thead><tr><th>验收标准</th><th>平均 FPS</th><th>帧预算与达标率</th><th>P99 · ms</th><th>1% Low · FPS</th><th>本次判定</th></tr></thead><tbody id="tiers"></tbody></table></section>
<p id="tierChecks"></p>
<p>自动模式按渲染设备的显存架构分档。统一内存使用第一档，非统一内存按专用显存低于 8 GiB 或至少 8 GiB 分为后两档。分档是项目验收标准。手动选择只切换门槛，测试画质和实际设备保持不变。未评估的档位没有实测结论。候选版长测还须通过通用稳定性门槛。</p>
<section id="soak" hidden><h2>连续压力测试</h2>
<div class="line"><a id="oldSoak" href="reference-soak/index.html" class="old">基准版 · 分时数据</a><a id="newSoak" href="soak/index.html">候选版 · 分时数据</a></div>
<svg id="trend" viewBox="0 0 940 230" role="img" aria-label="基准与候选版本的分时帧率"></svg>
<p>按基准版、候选版顺序分别启动，按各自的测试时间对齐。圆点表示约 10 秒的平均 FPS，悬停查看卡顿数量。播放到整圈结束，末段时长可能较短。</p><h2>候选版长测 · 显卡与队列</h2><p id="sensors" style="white-space:pre-line"></p></section>
<h2>画质对照</h2>
<nav id="shots"></nav>
<p id="source"></p>
<figure><img id="rhs" alt="候选版原图"><img id="lhs" alt="基准版原图"><div id="split"></div><input id="range" type="range" min="0" max="100" step=".1" value="50" aria-label="左右拖动对比两版画面"></figure>
<div class="line"><a id="before" class="old">左侧原图</a><b id="imageinfo"></b><a id="after">右侧原图</a></div>
<h2>60 FPS 帧预算</h2>
<div class="line"><span><b class="old" id="oldRate"></b>　<b class="new" id="newRate"></b></span><span id="paceDelta"></span></div>
<p>每帧不超过 1000 ÷ 60 毫秒即达标。上方显示各轮达标率的中位数，版本回归验收通过不代表全程达到 60 FPS。</p>
<nav id="pairs" aria-label="切换测试轮次"></nav>
<svg id="framePlot" viewBox="0 0 940 206" role="img" aria-label="两版每帧时长与 60 FPS 目标，单位为毫秒"></svg>
<input id="cursor" type="range" min="1" max="194" value="1" aria-label="查看采样帧">
<div class="line"><output for="cursor" id="readout"></output><small>拖动滑块或按方向键查看每帧耗时</small></div>
<h2>所有计时帧</h2>
<p id="allFrames"></p><p>综合 FPS 为总帧数除以总时长。P99、1% Low 和连卡回归使用全部计时帧。常规帧时间、GPU P95 和进程峰值内存保留各轮中位数判定。</p>
<h2>候选版帧同步与命令调度</h2>
<div class="scroll"><table><thead><tr><th>每轮统计的中位数</th><th>每帧中位数</th><th>P95</th><th>单帧峰值</th><th>每轮合计</th></tr></thead><tbody id="native"></tbody></table></div><p id="pso"></p><p id="slowDetail"></p>
<div class="cols"><section><h2>性能与内存</h2><div class="scroll"><table><thead><tr><th>每轮统计的中位数</th><th class="old">基准版</th><th class="new">候选版</th><th>变化</th></tr></thead><tbody id="metrics"></tbody></table></div>
<p>1% Low 用最慢 1% 帧的平均时长换算，每轮取最慢两帧。单帧达到 50 毫秒计卡顿，连续超时记录连续超过 60 FPS 帧预算的最长帧数。</p></section>
<section><h2>GPU 分段耗时</h2><div id="stages"></div><p id="cpu"></p><p>条形图使用统一比例尺对比中位数。P95 表示 95% 的样本不超过该时长。CPU、GPU 和驱动可能同时工作，各项耗时不能直接相加。</p></section></div>
<h2>候选版主场景耗时</h2>
<div class="scroll"><table><thead><tr><th>GPU 通道</th><th>中位数 · ms</th><th>P95 · ms</th></tr></thead><tbody id="sceneDetail"></tbody></table></div>
<h2>绘制、空间剔除与任务调度</h2>
<div class="scroll"><table><thead><tr><th>每轮工作量</th><th>基准版每帧中位数</th><th>候选版每帧中位数</th><th>候选版合计</th><th>样本</th></tr></thead><tbody id="work"></tbody></table></div>
<p id="assetWork"></p>
<p>各项独立取多轮中位数。阴影包含在绘制总数中。逐帧加回自动 LOD 节省的三角形数，核对几何负载与时域历史。记录合批前后的绘制调用，原生后端允许变更分组。三角形数按 GPU 遮挡前统计，遮挡候选数不代表实际剔除数。GPU 只统计时间戳有效帧，CPU 统计全部 194 帧。旧版缺失的指标记为「—」。<a href="work.csv">下载各轮工作量</a></p>
<h2>逐轮结果</h2><div class="scroll"><table><thead><tr><th>按运行顺序</th><th>FPS</th><th>达标帧</th><th>1% Low</th><th>最慢帧</th><th>连续超时</th><th>帧 P50</th><th>帧 P95</th><th>帧 P99</th><th>连卡段</th><th>最长连卡</th><th>GPU P95</th><th>有效 GPU 帧</th><th>专用峰值 MiB</th><th>原始记录</th></tr></thead><tbody id="runs"></tbody></table></div>
<h2>六轮资源回收</h2><p>每轮清空三维缓存，限制材质预算到 1 MiB，再恢复正常预算。折线记录每轮第 12 帧的进程专用提交量，单位为 MiB。</p>
<svg viewBox="0 0 820 126" role="img" aria-label="六轮重载后的进程专用提交" id="chart"></svg>
<p id="cache"></p>
<footer><small id="sha"></small><nav><a href="report.json">完整判定</a><a href="runs.csv">帧时汇总</a><a href="quality.csv">画质数据</a><a href="render.csv">渲染与调度</a><a href="residency/.codex/qa/residency.csv">内存数据</a></nav></footer>
</main>
<script>
const data=__FUYA_DATA__,el=id=>document.getElementById(id),fmt=v=>Number(v).toFixed(2);
const a=data.summary.reference,b=data.summary.candidate;
__SENSOR_JS__
const title={frameP99:"帧 P99 · ms",low1Fps:"1% Low · FPS",hitchBurstsPer1k:"每千帧连卡段数",hitchBurstFramesPer1k:"每千帧连卡帧数",longestHitch:"最长连卡帧数",hitchBursts:"连卡段数"};
const section={short:"合并短测",long:"连续长测",absolute:"长测绝对门槛"};
const describeStatus=v=>v==null?"数据不完整":v?"通过":"未通过";
el("verdict").textContent=data.traceFailures.length?"记录异常":data.passed?"强制验收通过":"存在未达标项";
el("status").textContent="版本回归 "+describeStatus(data.regressionPassed)+"　/　长测稳定性 "+describeStatus(data.stabilityPassed)+"　/　显卡档位 "+describeStatus(data.tierPassed)+"　/　稳定 60 FPS "+describeStatus(data.stable60);
renderTier(data.tier,data.telemetry,data.traceFailures.length,false);
el("verdict").className=data.passed?"new":"old";
if(!data.passed){
 let reasons={"adapter mismatch":"检测到渲染设备不一致","tier.adapterUnknown":"无法自动识别设备档位","tier.fps":"档位平均帧率","tier.frameP99":"档位 P99","tier.budgetCoverage":"档位帧预算达标率","tier.low1Fps":"档位 1% Low","private memory drift":"反复卸载后的专用提交增长超过 32 MiB",frameP50:"帧时间中位数",frameP95:"帧时间 P95",gpuP95:"GPU P95",privateMiB:"专用提交峰值","hitch rate":"卡顿比例"};
 for(const g of data.gates){
  reasons[g.scope+"."+g.metric]=section[g.scope]+" · "+title[g.metric];
 }
 el("failed").hidden=false;el("failed").textContent="未通过的检查包括 "+data.failed.map(v=>reasons[v]||v).join("、");
}
el("intro").textContent=data.versions.join("   →   ")+"    ·    Direct3D "+data.backend+"    ·    1440 × 810    ·    每版 "+data.pairs+" 轮，每轮预热 36 帧后记录 194 帧";
el("sha").textContent="场景 SHA-256   "+data.scene.slice(0,16)+"…";
const labels={"court-ao":"全景 · 遮蔽","court-flat":"全景 · 关闭遮蔽","detail-ao":"近景 · 遮蔽","detail-flat":"近景 · 关闭遮蔽",temporal:"时域重建",spatial:"空间放大",economy:"流畅画质",moving:"移动镜头",actor:"角色特写",flowers:"植被细节"};
data.quality.forEach((s,i)=>{
 let button=document.createElement("button");button.textContent=labels[s.name];el("shots").appendChild(button);
 button.onclick=()=>{for(let tab of el("shots").children)tab.setAttribute("aria-pressed",tab===button);
 el("source").textContent=(s.route==="gameplay"?"场景回放第 "+s.frame+" 帧":"固定机位")+" · 拖动分隔线对比两版原图。行进路线单独测速，计时期间不截图。";
 el("before").href=el("lhs").src=s.route+"-a/.codex/qa/"+s.name+".png";
 el("after").href=el("rhs").src=s.route+"-b/.codex/qa/"+s.name+".png";
 el("imageinfo").textContent="差异 "+s.changedPixels+" 像素    ·    SSIM "+s.ssim.toFixed(5)+"    ·    PSNR "+(s.changedPixels?fmt(s.psnrDb)+" dB":"∞")};if(!i)button.click();
});
el("range").oninput=e=>{let v=Number(e.target.value);el("split").style.left=v+"%";el("lhs").style.clipPath="inset(0 "+(100-v)+"% 0 0)"};
function drawSvg(parent,tag,attrs,text){
 let element=document.createElementNS("http://www.w3.org/2000/svg",tag);
 for(let key in attrs)element.setAttribute(key,attrs[key]);
 if(text!=null)element.textContent=text;parent.appendChild(element);return element;
}
const delta=100*(b.budget60-a.budget60);
el("oldRate").textContent="基准版   "+fmt(100*a.budget60)+"%";
el("newRate").textContent="候选版   "+fmt(100*b.budget60)+"%";
el("paceDelta").textContent=(delta>0?"+":"")+fmt(delta)+" 个百分点";
// All pairs share the same linear scale. Plot every frame, including those
// whose asynchronous GPU timestamp had not resolved when the route ended.
const plot=el("framePlot"),limit=1000/data.targetFps,upper=Math.ceil(Math.max(60,...data.runs.map(v=>v.frameMax))/10)*10;
const plotX=i=>65+860*i/(b.frames-1),plotY=v=>176-158*v/upper;
for(let [ms,label,color] of [[upper,upper+" ms","#a4b8b8"],[50,"50","#e2a294"],[limit,fmt(limit),"#e2e8dc"]]){
 drawSvg(plot,"line",{x1:65,x2:925,y1:plotY(ms),y2:plotY(ms),stroke:color,"stroke-width":1,"stroke-dasharray":"4 5"});
 drawSvg(plot,"text",{x:55,y:plotY(ms)+(ms===50?-2:7),"text-anchor":"end",fill:color},label);
}
for(let n of [1,50,100,150,b.frames])drawSvg(plot,"text",{x:plotX(n-1),y:196,"text-anchor":"middle",fill:"#a4b8b8"},n);
const lines=["#edbc85","#89dcc3"].map(stroke=>drawSvg(plot,"polyline",{fill:"none",stroke,"stroke-width":1.6,"stroke-linejoin":"round"}));
const marker=drawSvg(plot,"line",{y1:12,y2:176,stroke:"white","stroke-width":1.3});
let series;
function inspectFrame(n){
 let i=Number(n)-1;marker.setAttribute("x1",plotX(i));marker.setAttribute("x2",plotX(i));
 el("readout").textContent="第 "+n+" 帧　基准版 "+fmt(series[0][i])+" ms　候选版 "+fmt(series[1][i])+" ms";
}
el("cursor").oninput=e=>inspectFrame(e.target.value);
for(let pair=1;pair<=data.pairs;pair++){
 let button=document.createElement("button");button.textContent="第 "+pair+" 组";el("pairs").append(button);
 button.onclick=()=>{
  for(let tab of el("pairs").children)tab.setAttribute("aria-pressed",tab===button);
  series=["reference-","candidate-"].map(prefix=>data.frameTimes[prefix+pair]);
  lines.forEach((line,j)=>line.setAttribute("points",series[j].map((v,i)=>plotX(i)+","+plotY(v)).join(" ")));
  let slowest=series[1].indexOf(Math.max(...series[1]))+1;el("cursor").value=slowest;inspectFrame(slowest);
 };if(pair===1)button.click();
}
function row(table,values){let tr=el(table).insertRow();for(let s of values)tr.insertCell().textContent=s;return tr}
for(let [key,label] of Object.entries({fps:"平均 FPS",budget60:"60 FPS 达标率",low1Fps:"1% Low · FPS",overBudgetStreak:"连续超时 · 帧",frameMax:"最慢帧 · ms",frameP50:"帧 P50 · ms",frameP95:"帧 P95 · ms",frameP99:"帧 P99 · ms",gpuP95:"GPU P95 · ms",hitches:"卡顿比例",privateMiB:"专用峰值 · MiB",workingMiB:"工作集峰值 · MiB"})){
 let ratio=key==="hitches"||key==="budget60",frames=key==="overBudgetStreak",diff=b[key]-a[key];
 let format=v=>ratio?fmt(v*100)+"%":frames?String(v):fmt(v);
 let change=(diff>0?"+":"")+(frames?diff+" 帧":ratio?fmt(diff*100)+" 个百分点":a[key]?fmt(diff*100/a[key])+"%":"—");
 row("metrics",[label,format(a[key]),format(b[key]),change]);
}
for(let [key,label] of Object.entries({prepare_gpu_ms:"准备",shadow_gpu_ms:"阴影",world_gpu_ms:"主场景",post_gpu_ms:"后处理"})){
 let line=document.createElement("div");line.className="line";let val=document.createElement("b");
 let old=document.createElement("span"),now=document.createElement("span");old.className="old";now.className="new";
 old.textContent=a[key]==null?"—":fmt(a[key]);now.textContent=fmt(b[key])+" ms";val.append(old," → ",now);line.append(label,val);el("stages").append(line);
 for(let version of [a,b])if(version[key]!=null){
  let bar=document.createElement("i");bar.className=version===a?"old":"new";bar.style.width=Math.min(100,version[key]*100/Math.max(a.gpuP50,b.gpuP50))+"%";el("stages").append(bar);
 }
 let tail=document.createElement("small");tail.textContent="P95   "+compareTime(key+"_p95");el("stages").append(tail);
}
function compareTime(key){return (a[key]==null?"—":fmt(a[key]))+" → "+fmt(b[key])+" ms"}
el("cpu").textContent="CPU 渲染提交   "+compareTime("render_cpu_ms")+"　P95   "+compareTime("render_cpu_ms_p95");
el("cpu").textContent+="。候选版帧开始阶段 "+fmt(b.begin_ms)+" ms（含缓冲区等待），后续场景录制与提交 "+fmt(b.record_ms)+" ms。";
for(const [k,label] of Object.entries({solid_ms:"不透明物体与光照",visibility_ms:"GPU 遮挡检测",foliage_ms:"植被与透明度测试",overlay_ms:"天空、水面与叠加"}))
 row("sceneDetail",[label,fmt(b[k]),fmt(b[k+"_p95"])]);
const count=v=>v==null?"—":v.toLocaleString("zh-CN");
const ref=data.pooled.reference,cur=data.pooled.candidate;
el("allFrames").textContent="每版 "+cur.frames+" 帧，综合 FPS "+fmt(ref.fps)+" → "+fmt(cur.fps)+"，P95 "+fmt(ref.frameP95)+" → "+fmt(cur.frameP95)+" ms，卡顿帧 "+ref.hitchCount+" → "+cur.hitchCount+"。候选版在 "+data.pooled.fasterPairs+" / "+data.pairs+" 组中更快。配对增幅中位数 "+fmt(100*data.pooled.medianDelta)+"%。";
for(const g of data.gates){
 let ref=g.scope==="short"?data.pooled.reference:g.scope==="long"?data.referenceSoak:null;
 let base=ref?(g.metric.endsWith("Per1k")?1000*ref[g.metric.slice(0,-5)]/ref.frames:ref[g.metric]):null;
 let show=v=>g.metric.endsWith("Per1k")?Number(v).toFixed(4):fmt(v);
 let tr=row("gates",[section[g.scope],title[g.metric],base==null?"—":show(base),show(g.actual),(g.op===">="?"≥ ":"≤ ")+show(g.limit),g.passed?"通过":"超限"]);
 tr.className=g.passed?"":"old";
}
function stats(label,s){
 if(!s)return;
 row("tail",[label,fmt(s.seconds),s.frames,fmt(s.fps),fmt(s.frameP99),fmt(s.low1Fps),s.hitchCount,s.hitchBursts,s.hitchBurstFrames,s.longestHitch,fmt(100*s.budget60)+"%"]);
}
stats("短测 · 基准",ref);stats("短测 · 候选",cur);
stats("长测 · 基准",data.referenceSoak);stats("长测 · 候选",data.soak);
if(data.referenceSoak||data.soak){
 el("soak").hidden=false;
 el("oldSoak").hidden=!data.referenceSoak;
 el("newSoak").hidden=!data.soak;
 el("sensors").textContent=data.soak?describeMonitor(data.telemetry):"";
 const root=el("trend"),series=data.referenceWindows.concat(data.windows);
 const xmax=Math.max(...series.map(w=>w.endSeconds)),ymax=Math.ceil(Math.max(60,...series.map(w=>w.fps))/10)*10;
 const xx=t=>52+856*t/xmax,yy=f=>190-160*f/ymax;
 for(let v of [0,30,60]){
  drawSvg(root,"line",{x1:52,x2:908,y1:yy(v),y2:yy(v),stroke:"#596668","stroke-dasharray":"4 4"});
  drawSvg(root,"text",{x:42,y:yy(v)+5,"text-anchor":"end",fill:"#b3c3c3"},v);
 }
 for(let i=0;i<=6;i++)drawSvg(root,"text",{x:xx(i*xmax/6),y:214,"text-anchor":"middle",fill:"#b3c3c3"},Math.round(i*xmax/6)+"s");
 for(let [name,group,color] of [["基准版",data.referenceWindows,"#edbc85"],["候选版",data.windows,"#89dcc3"]]){
  const points=group.map(w=>[xx((w.startSeconds+w.endSeconds)/2),yy(w.fps)]);
  drawSvg(root,"polyline",{points:points.map(p=>p.join(",")).join(" "),stroke:color,fill:"none","stroke-width":2.5});
  points.forEach(([cx,cy],i)=>{
   const p=drawSvg(root,"circle",{cx,cy,r:3.5,fill:color}),w=group[i];
   drawSvg(p,"title",{},name+"　"+fmt(w.startSeconds)+"–"+fmt(w.endSeconds)+" 秒　"+fmt(w.fps)+" FPS　"+w.hitchCount+" 帧卡顿");
  });
 }
}
for(const [key,label] of Object.entries({fence_ms:"栅栏等待 · ms",acquire_ms:"资源获取 · ms",allocator_ms:"分配器重置 · ms",queue_depth:"队列深度",native_draws:"原生绘制调用",async_dispatches:"异步计算调度",hiz_levels:"Hi-Z 层数",hiz_texels:"Hi-Z 纹素"})){
 const ms=key.endsWith("_ms");
 row("native",[label,ms?fmt(b[key]):count(b[key+"_p50"]),ms?fmt(b[key+"_p95"]):count(b[key+"_p95"]),ms?fmt(b[key+"_max"]):count(b[key+"_max"]),count(b[key+"_total"])]);
}
el("pso").textContent="PSO 缓存从首个样本到末个样本，累计命中 "+count(b.pso_hits_first)+" → "+count(b.pso_hits)+"，累计未命中 "+count(b.pso_misses_first)+" → "+count(b.pso_misses)+"。累计值包含预热期。";
if(data.pooled.hitchMeans){
 const h=data.pooled.hitchMeans;
 el("slowDetail").textContent="候选版全部 "+cur.hitchCount+" 个卡顿帧平均用时 "+fmt(h.wall_ms)+" ms。帧开始 "+fmt(h.begin_ms)+" ms，其中栅栏等待 "+fmt(h.fence_ms)+" ms、资源获取 "+fmt(h.acquire_ms)+" ms、分配器重置 "+fmt(h.allocator_ms)+" ms。录制和提交 "+fmt(h.record_ms)+" ms，呈现 "+fmt(h.present_ms)+" ms。";
}
const groups=[
 ["GPU",{triangles:"遮挡前的三角形",lod_triangles_saved:"自动 LOD 节省三角形",draws:"实际绘制调用",shadows:"其中阴影绘制",merged_draws:"合批节省调用",merged_shadows:"其中阴影合并"}],
 ["CPU",{cull_candidates:"空间剔除候选",cull_rejected:"排除对象",cull_groups:"空间分组",render_jobs:"渲染任务",binds_skipped:"跳过重复绑定",
   graph_passes:"渲染图通道",command_lists:"命令列表",worker_lists:"其中工作线程录制",indirect_draws:"间接绘制调用",occlusion_candidates:"遮挡检测候选",lod_tests:"自动 LOD 判断",lod_reduced:"新增降级实例"}]
];
for(const [clock,fields] of groups)for(const [key,label] of Object.entries(fields)){
 row("work",[label,count(a[key+"_p50"]),count(b[key+"_p50"]),count(b[key+"_total"]),clock+" · "+(clock==="GPU"?b.validGpu:b.frames)+" 帧"]);
}
el("assetWork").textContent="候选版使用 "+count(b.workers)+" 个工作线程。每轮累计异步处理 "+count(b.async_assets)+" 份资源，调度 "+count(b.async_jobs)+" 个资源任务，累计等待 "+fmt(b.asset_wait_ms)+" ms。以上按每轮末帧记录取中位数。";
data.runs.forEach(v=>{
 let tr=row("runs",[v.name.replace("reference-","基准 ").replace("candidate-","候选 "),fmt(v.fps),v.met60+" / "+v.frames,fmt(v.low1Fps),fmt(v.frameMax),v.overBudgetStreak,fmt(v.frameP50),fmt(v.frameP95),fmt(v.frameP99),v.hitchBursts,v.longestHitch,fmt(v.gpuP95),v.validGpu+" / "+v.frames,fmt(v.privateMiB)]);
 let cell=tr.insertCell();for(let [l,t] of [[".codex/qa/walk.csv","帧时"],["process.csv","内存"]]){let link=document.createElement("a");link.href=v.name+"/"+l;link.textContent=t;cell.append(link," ")}
});
let mib=v=>v/1048576,mem=data.cycles.map(c=>mib(c.private_bytes)),max=Math.max(...mem),min=Math.min(...mem),points=[];
function svg(tag,attrs,text){drawSvg(el("chart"),tag,attrs,text)}
mem.forEach((n,i)=>{let x=60+i*140,y=83-45*(n-min)/Math.max(100,max-min);points.push(x+","+y);
 svg("circle",{cx:x,cy:y,r:4,fill:"#8BE4C7"});
 svg("text",{x,y:y-14,fill:"#e5eeec","text-anchor":"middle"},fmt(n));
 svg("text",{x,y:114,fill:"#a4b8b8","text-anchor":"middle"},"第 "+(i+1)+" 轮")});
svg("polyline",{points:points.join(" "),stroke:"#8be4c7","stroke-width":2,fill:"none"});
let c=data.cycles[5];el("cache").textContent="第六轮相比第二轮变化 "+fmt(mem[5]-mem[1])+" MiB。末轮纹理载荷 "+fmt(mib(c.texture_bytes))+" MiB，网格 "+fmt(mib(c.mesh_bytes))+" MiB，视图目标 "+fmt(mib(c.target_bytes))+" MiB。这些数值不包含全部驱动分配。";
</script></html>
'@
    $html.Replace('__SENSOR_JS__',$sensorScript).Replace('__FUYA_DATA__',$public.Replace('<','\u003c')) |Set-Content -LiteralPath (Join-Path $out 'index.html') -Encoding utf8
    $runs |Format-Table name,frames,validGpu,fps,frameP50,frameP95,gpuP95,privateMiB -AutoSize
    $runs |Format-Table name,met60,low1Fps,frameP99,hitchBursts,hitchBurstFrames,longestHitch,overBudgetStreak,frameMax -AutoSize
    $gates|Format-Table scope,metric,actual,op,limit,passed -AutoSize
    if($soak.tier){$soak.tier.gates|Format-Table scope,metric,actual,op,limit,passed -AutoSize}
    Write-Output "Hardware target: $($report.tier.selected)  Passed: $($report.tierPassed)"
    Write-Output "Regression: $($report.regressionPassed)  Continuous stability: $($report.stabilityPassed)  Stable 60: $($report.stable60)"
    if($errors.Count){throw ('Performance gate failed: '+($errors -join ', '))}
    Write-Output 'Performance, memory and image gates passed.'
    }finally{
        $env:FUYA_CACHE_DIR=$oldCache
        $env:TEMP=$oldTemp
        $env:TMP=$oldTmp
    }
    return
}
if(-not $Executable){$Executable=Join-Path $root ".codex\bin-$version\FuyaEngine.exe"}
$exe=(Resolve-Path -LiteralPath $Executable).Path
$dir=Join-Path $root '.codex\qa'
[void][IO.Directory]::CreateDirectory($dir)
# Fixed, unshipped test fixture. Test the whole editor -> single-file player
# path without injecting any special vehicle or terrain code in the game.
if('terrain' -in $Scenes){
    $run=Join-Path $dir ("terrain-"+[DateTime]::UtcNow.ToString("yyyyMMdd-HHmmssfff"))
    $qa=Join-Path $run '.codex\qa'
    [void][IO.Directory]::CreateDirectory($qa)
    "Terrain run: $run"
    $utf=[Text.UTF8Encoding]::new($false)
    [IO.File]::WriteAllText((Join-Path $run 'Controls.txt'),@"
new 3D
field 64 257
paintMud -6 -5 2
stamp road 9 -0.85 -5 4.8 0.65 0
stamp wet 9 -0.85 1 4 0.88 0
stamp channel 11 -8 8 2 0.8 0
stamp channel2 11 -5 8 2 0.8 0
stamp ramp 12 6 2 1 1 12
stamp post 13 5 -5 1 1 0
stamp rock 14 7 -4 1 1 0
stamp crate 15 -5 0 1 1 0
stamp vehicle 16 0 -6 1 1 0
camera 0 0 0 15 47 25 56 0
rewind vehicle
"@,$utf)
    $editor=Start-Process -FilePath $exe -WorkingDirectory $run -ArgumentList '--compose Controls.txt' -WindowStyle Hidden -PassThru
    if(-not $editor.WaitForExit(240000)){throw 'Timed out testing terrain authoring'}
    Get-Content -LiteralPath (Join-Path $qa 'authoring.txt')
    if($editor.ExitCode){
        $errorLog=Join-Path $qa 'studio-error.txt'
        if(Test-Path -LiteralPath $errorLog){Get-Content -LiteralPath $errorLog -Encoding utf8}
        throw "Editor workflow failed $($editor.ExitCode)"
    }
    $isolated=Join-Path $run 'player'
    $playerQa=Join-Path $isolated '.codex\qa'
    [void][IO.Directory]::CreateDirectory($playerQa)
    $target=Join-Path $isolated 'Controls.exe'
    Copy-Item -LiteralPath (Join-Path $run 'Controls\Build\Controls.exe') -Destination $target
    [IO.File]::WriteAllText((Join-Path $playerQa 'replay.txt'),@"
0 - 1 0 0
10 W 0 0 0
45 WBL 0 0 0
50 W 1 0 0
120 W 1 0 0
"@,$utf)
    $proc=Start-Process -FilePath $target -WorkingDirectory $isolated -ArgumentList '--replay' -WindowStyle Hidden -PassThru
    if(-not $proc.WaitForExit(180000)){throw 'Terrain replay timed out'}
    $lines=Get-Content -LiteralPath (Join-Path $playerQa 'replay-result.txt')
    if($proc.ExitCode -or $lines[-1] -notmatch '^frame=120 .*phase=Playing error=$'){throw 'Terrain replay failed'}
    $readings=Import-Csv -LiteralPath (Join-Path $playerQa 'drive.csv')
    $last=$readings[-1]
    if($last.frame -ne '120' -or $last.low -ne '1' -or $last.locked -ne '1' -or
       $last.peakNm -ne '565' -or [double]$last.rutMm -le 0 -or [double]$last.z -le -6){
        throw 'Exported vehicle, soil response or control mapping changed'
    }
    "Passed standalone: $($last.rutMm) mm, z=$($last.z), locked=$($last.locked), low=$($last.low), peak=$($last.peakNm) Nm"
    if($ShippingPlayer){
        # A clean build of the player must consume exactly the same document.
        # Export from a private tool directory so installed tools never change.
        $ship=Join-Path $run 'shipping'
        $shipQa=Join-Path $ship '.codex\qa'
        [void][IO.Directory]::CreateDirectory($shipQa)
        $tool=Join-Path $ship 'FuyaEngine.exe'
        Copy-Item -LiteralPath $exe -Destination $tool
        Copy-Item -LiteralPath $ShippingPlayer -Destination (Join-Path $ship 'FuyaPlayer.exe')
        Copy-Item -LiteralPath (Join-Path $run 'Controls\Controls.fuya') -Destination $ship
        $export=Start-Process -FilePath $tool -WorkingDirectory $ship -ArgumentList '--export-project Controls.fuya' -WindowStyle Hidden -PassThru
        if(-not $export.WaitForExit(90000) -or $export.ExitCode){throw 'Player-only export failed'}
        $only=Join-Path $ship 'Build'
        $onlyExe=Join-Path $only 'Controls.exe'
        $onlyQa=Join-Path $only '.codex\qa'
        [void][IO.Directory]::CreateDirectory($onlyQa)
        Copy-Item -LiteralPath (Join-Path $playerQa 'replay.txt') -Destination $onlyQa
        $replay=Start-Process -FilePath $onlyExe -WorkingDirectory $only -ArgumentList '--replay' -WindowStyle Hidden -PassThru
        if(-not $replay.WaitForExit(180000) -or $replay.ExitCode){throw 'Player-only replay failed'}
        foreach($result in 'replay-result.txt','drive.csv'){
            $ref=(Get-FileHash -LiteralPath (Join-Path $playerQa $result)).Hash
            if((Get-FileHash -LiteralPath (Join-Path $onlyQa $result)).Hash -ne $ref){throw "Player diverged: $result"}
        }
        $reject=Start-Process -FilePath $onlyExe -WorkingDirectory $only -ArgumentList '--smoke-sky' -WindowStyle Hidden -PassThru
        if(-not $reject.WaitForExit(15000) -or $reject.ExitCode -ne 2){throw 'Test-only switch accepted by shipping player'}
        'Player-only export and replay matched. Test routes disabled.'
    }
}
foreach ($scene in $Scenes) {
    if($scene -eq 'terrain'){continue}
    $flags=@('--smoke')
    $target=$exe
    if($scene -in @('demo','sweep')) { $target=Join-Path (Split-Path -Parent $exe) 'FuyaLab.exe' }
    if($scene -notin @('demo','sweep','studio')) { $target=Join-Path (Split-Path -Parent $exe) 'FuyaTemple.exe' }
    if($scene -notin @('demo','temple','studio')) { $flags += "--$scene" }
    $start=[datetime]::UtcNow
    $err=Join-Path $dir "$scene.err"
    $p=Start-Process -FilePath $target -WorkingDirectory $root -ArgumentList $flags -WindowStyle Hidden -PassThru -RedirectStandardError $err
    if(-not $p.WaitForExit(180000)){throw "Timed out testing $scene"}
    if($p.ExitCode -ne 0) {
        Get-Content -LiteralPath $err
        throw "Scene $scene returned $($p.ExitCode)"
    }
    $shot=Get-Item -LiteralPath (Join-Path $dir "$scene.png")
    if ($shot.LastWriteTimeUtc -lt $start -or $shot.Length -lt 1024){throw "No fresh capture for $scene"}
    "Passed $scene  $($shot.FullName)"
}

if('studio' -in $Scenes){
    foreach($game in @('FromBlank','StarRun','Startide','Reactor','Blank3D','Skyway','Arena','Ruins','Vale','Dawn','Mist','Horizon','Tides','Wilds','Frost','Summit')){
        $isolated=Join-Path $dir ("solo-"+[guid]::NewGuid().ToString('N'))
        [void][IO.Directory]::CreateDirectory($isolated)
        $target=Join-Path $isolated "$game.exe"
        Copy-Item -LiteralPath (Join-Path $dir "$game.exe") -Destination $target
        if(@(Get-ChildItem -LiteralPath $isolated -Force).Count -ne 1){throw 'Expected a single executable'}
        $qa=Join-Path $isolated '.codex\qa'
        [void][IO.Directory]::CreateDirectory($qa)
        $flag=if($game -in @('Mist','Horizon','Tides','Wilds','Frost','Summit')){'--smoke-mist'}elseif($game -eq 'Dawn'){'--smoke-dawn'}elseif($game -eq 'Vale'){'--smoke-valley'}elseif($game -eq 'Ruins'){'--smoke-ruins'}elseif($game -eq 'Arena'){'--smoke-arena'}elseif($game -eq 'Blank3D'){'--smoke-blank3d'}elseif($game -eq 'Skyway'){'--smoke-sky'}elseif($game -eq 'Reactor'){'--smoke-reactor'}elseif($game -eq 'Startide'){'--smoke-flow'}else{'--smoke'}
        $p=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList $flag -PassThru -RedirectStandardError (Join-Path $dir "$game.err")
        if(-not $p.WaitForExit(260000)){throw "Timeout $game"}
        $shot=Join-Path $qa 'player.png'
        if($game -in @('Mist','Horizon','Tides','Wilds','Frost','Summit')){
            Get-Content -LiteralPath (Join-Path $dir "$game.err")
            if($p.ExitCode -ne 0){throw 'Open world route failed'}
            $resume=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList '--resume-mist' -PassThru -RedirectStandardError (Join-Path $dir "$game-resume.err")
            if(-not $resume.WaitForExit(85000) -or $resume.ExitCode -ne 0){throw 'Exploration restore failed'}
            foreach($screen in @('title11','intro11','atlas11','meadow11','lake11','boss11','harbor11','resume11')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing expedition frame $screen"}
                $name=if($game -eq 'Horizon'){$screen.Replace('11','12')}elseif($game -eq 'Tides'){$screen.Replace('11','13')}elseif($game -eq 'Wilds'){$screen.Replace('11','14')}elseif($game -eq 'Frost'){$screen.Replace('11','15')}elseif($game -eq 'Summit'){$screen.Replace('11','20')}else{$screen}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$name.png") -Force
            }
            if($game -in @('Wilds','Frost','Summit')){
                $suffix=if($game -eq 'Wilds'){'14'}elseif($game -eq 'Frost'){'15'}else{'20'}
                foreach($name in @("pass$suffix","edge$suffix")){
                    $capture=Get-Item -LiteralPath (Join-Path $qa "$name.png")
                    if($capture.Length -lt 1024){throw "Missing boundary capture $name"}
                    Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$name.png") -Force
                }
            }
            $shot=Join-Path $qa 'harbor11.png'
        }
        if($game -eq 'Dawn'){
            if($p.ExitCode -ne 0){Get-Content -LiteralPath (Join-Path $dir "$game.err");throw 'Story run failed'}
            $resume=Start-Process -FilePath $target -WorkingDirectory $isolated -WindowStyle Hidden -ArgumentList '--smoke-resume' -PassThru -RedirectStandardError (Join-Path $dir 'resume10.err')
            if(-not $resume.WaitForExit(60000) -or $resume.ExitCode -ne 0){throw 'Journey restore failed'}
            foreach($screen in @('dawn1','dawn2','dawn3','dawn4','dawn6','field10','sunset10','boss10','fight10','resume10')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing story frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'boss10.png'
        }
        if($game -eq 'Vale'){
            foreach($screen in @('vale1','vale2','vale3','vale4','fight9')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing valley frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'vale2.png'
        }
        if($game -eq 'Ruins'){
            foreach($screen in @('ruins1','ruins2','ruins3','ruins4','fight8')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing adventure frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'ruins2.png'
        }
        if($game -eq 'Skyway'){
            foreach($index in 1..5){
                $capture=Get-Item -LiteralPath (Join-Path $qa "sky$index.png")
                if($capture.Length -lt 1024){throw "Missing Skyway frame $index"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "sky$index.png") -Force
            }
            $shot=Join-Path $qa 'sky2.png'
        }
        if($game -eq 'Reactor'){
            foreach($screen in @('aim','blast','second','complete')){
                $capture=Get-Item -LiteralPath (Join-Path $qa "$screen.png")
                if($capture.Length -lt 1024){throw "Missing physics frame $screen"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "$screen.png") -Force
            }
            $shot=Join-Path $qa 'aim.png'
        }
        if($game -eq 'Startide'){
            foreach($index in 1..4){
                $capture=Get-Item -LiteralPath (Join-Path $qa "flow$index.png")
                if($capture.Length -lt 1024){throw "Missing campaign frame $index"}
                Copy-Item -LiteralPath $capture.FullName -Destination (Join-Path $dir "flow$index.png") -Force
            }
            $shot=Join-Path $qa 'flow1.png'
        }
        if($p.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $shot)){throw "Standalone player failed $game"}
        Copy-Item -LiteralPath $shot -Destination (Join-Path $dir "$game.png") -Force
        "Passed standalone $game"
    }
}
