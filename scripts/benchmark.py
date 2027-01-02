"""Headless CPU sampling and strict DX12 hardware comparisons. Python 3.9+."""
import argparse
import csv
import hashlib
import json
import math
import os
import re
import subprocess
from pathlib import Path
from statistics import median


def require(ok, why):
    if not ok:
        raise ValueError(why)


def number(value, positive=False):
    require(type(value) in (int, float) and math.isfinite(value) and
            (value > 0 if positive else value >= 0), 'invalid measurement')
    return value


def cpu_rows(text):
    rows = list(csv.DictReader(text.lstrip('\ufeff').splitlines()))
    require([v['mode'] for v in rows] == ['serial', 'one', 'auto'], 'missing scheduling mode')
    for r in rows:
        for k in r.keys() - {'arch', 'mode', 'platform'}:
            r[k] = number(float(r[k]), True) if k.endswith('_ms') else number(int(r[k]))
        require((r['schema'], r['items'], r['rounds'], r['visible']) == (1, 65536, 120, 149455),
                'wrong work or result')
        require(r['logical'] > 0 and all(r[k] == rows[0][k] for k in ('arch','platform','logical')),
                'host changed')
        require(r['median_ms'] <= r['p95_ms'] <= r['p99_ms'] <= r['max_ms'], 'bad quantiles')
    return rows


def cpu(exe, repeats):
    runs = []
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    for _ in range(repeats):
        out = subprocess.run([str(exe.resolve()), '--benchmark'], check=True, text=True,
                             capture_output=True, timeout=120)
        print(out.stdout.rstrip())
        runs.append(cpu_rows(out.stdout))
    require(digest == hashlib.sha256(exe.read_bytes()).hexdigest(), 'executable changed')
    metrics = []
    for group in zip(*runs):
        require(all(all(r[k] == group[0][k] for k in ('platform','arch','logical','workers','mode'))
                    for r in group), 'inconsistent host')
        row = dict(group[0])
        for k in ('median_ms','p95_ms','p99_ms','max_ms','submitted','inlined'):
            row[k] = median(r[k] for r in group)
        metrics.append(row)
    return dict(schema='fuya.cpu.1', sha256=digest, samples=runs, medians=metrics,
                speedup=metrics[0]['median_ms']/metrics[2]['median_ms'])


PORTABLE = ('fuya','graph','surface')
TIMINGS = ('median_ms','p95_ms','p99_ms','max_ms')


def portable_medians(report):
    """Rebuild the summary from fixed-size CPU measurements, never from CTest duration."""
    h, runs = report['host'], report['samples']
    require(report['schema']=='fuya.portable.1' and 3<=len(runs)<=15 and
            re.fullmatch('[0-9a-f]{64}',report['source']) and
            re.fullmatch('local|[0-9a-f]{40}',report['revision']) and
            all(isinstance(h[k],str) and h[k] for k in ('model','system','compiler')) and
            set(report['binaries'])==set(PORTABLE) and
            all(re.fullmatch('[0-9a-f]{64}',v) for v in report['binaries'].values()),
            'incomplete portable report')
    observations = []
    workers = None
    for sample in runs:
        require(len(sample)==3, 'incomplete sample')
        rows = cpu_rows(sample[0])
        counts = [r['workers'] for r in rows]
        require(counts[:2]==[0,1] and (workers is None or counts==workers) and
                all(rows[0][k]==h[k] for k in ('platform','arch','logical')), 'CPU configuration changed')
        workers = counts
        batch = {r['mode']:r for r in rows}
        for text,name,items,checksum in [(sample[1],'graph',128,512),(sample[2],'surface',16384,345120)]:
            fields = text.strip().split(',')
            require(len(fields)==9 and fields[:5]==['1',name,str(items),'120',str(checksum)],
                    'wrong work or checksum: '+name)
            times = [number(float(v),True) for v in fields[5:]]
            require(times==sorted(times), 'unordered percentiles')
            batch[name] = dict(zip(TIMINGS,times))
        observations.append(batch)
    return {case:{k:median(obs[case][k] for obs in observations) for k in TIMINGS}
            for case in observations[0]}


def portable_source():
    """Fingerprint the portable benchmark inputs, including uncommitted local edits."""
    root = Path(__file__).resolve().parents[1]
    files = ('CMakeLists.txt','scripts/benchmark.py','src/graph.cpp','include/fuya/core.hpp',
             'include/fuya/graph.hpp','include/fuya/canvas.hpp','include/fuya/surface_graph.hpp',
             'include/fuya/surface_bake.hpp','tests/core_tests.cpp','tests/graph_tests.cpp',
             'tests/surface_tests.cpp')
    digest = hashlib.sha256()
    for name in files:
        digest.update(name.encode())
        digest.update(hashlib.sha256((root/name).read_bytes().replace(b'\r\n',b'\n')).digest())
    return digest.hexdigest()


def suite(directory, repeats):
    """Collect only executable digests and benchmark rows. No host names or user paths."""
    import platform
    require(repeats>=3, 'portable suite requires at least three trials')
    build = directory.parent if directory.name=='Release' else directory
    cache = (build/'CMakeCache.txt').read_text(encoding='utf-8')
    require(('CMAKE_BUILD_TYPE:STRING=Release\n' in cache or
             (build!=directory and 'CMAKE_CONFIGURATION_TYPES:' in cache)) and
            'FUYA_ASAN:BOOL=OFF' in cache, 'use a Release build without instrumentation')
    root = re.search(r'^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$',cache,re.M)
    require(root and Path(root[1]).resolve()==Path(__file__).resolve().parents[1], 'foreign source tree')
    configs = (build/'CMakeFiles').glob('*/CMakeCXXCompiler.cmake')
    compiler = max(configs,key=lambda f:f.stat().st_mtime_ns).read_text(encoding='utf-8')
    toolchain = ' '.join(re.search(r'set\(CMAKE_CXX_COMPILER_'+key+r' "([^"]+)"',compiler)[1]
                         for key in ['ID','VERSION'])
    if os.name=='nt':
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as key:
            model = winreg.QueryValueEx(key,'ProcessorNameString')[0].strip()
    else:
        info = Path('/proc/cpuinfo').read_text() if Path('/proc/cpuinfo').exists() else ''
        fields = dict(re.findall(r'^(model name|CPU implementer|CPU part|CPU revision)\s*:\s*(.+)$',info,re.M))
        model = fields.get('model name') or ' '.join(fields.values()) or platform.processor()
    exe = {k:(directory/(k+'_tests'+('.exe' if os.name=='nt' else ''))).resolve() for k in PORTABLE}
    def digests():
        return {k:hashlib.sha256(path.read_bytes()).hexdigest() for k,path in exe.items()}
    binaries, source = digests(), portable_source()
    samples = [[subprocess.run([str(path),'--benchmark'],check=True,text=True,capture_output=True,
                               timeout=120).stdout.strip() for path in exe.values()] for _ in range(repeats)]
    require(binaries==digests() and source==portable_source(), 'benchmark inputs changed during collection')
    core = cpu_rows(samples[0][0])[0]
    host = {k:core[k] for k in ('platform','arch','logical')}
    host.update(model=model,system=platform.release(),compiler=toolchain)
    result = dict(schema='fuya.portable.1',revision=os.environ.get('GITHUB_SHA','local'),
                  host=host,source=source,binaries=binaries,samples=samples)
    result['medians'] = portable_medians(result)
    return result


def host_key(d):
    return tuple(d['host'][k] for k in ('platform','arch','model','logical','system','compiler'))


def fleet(reports, hosted=False):
    """Validate the matrix without averaging different CPU families together."""
    rows = []
    hosts = set()
    for report in reports:
        medians = portable_medians(report)
        require(report.get('medians',medians)==medians, 'inconsistent CPU summary')
        key = host_key(report)
        require(key not in hosts, 'duplicate host configuration')
        hosts.add(key)
        rows.append(dict(report,medians=medians))
    require(rows and len({(r['revision'],r['source'],len(r['samples'])) for r in rows})==1,
            'missing runs or mixed revisions, sources or trial counts')
    if hosted:
        expected = {('windows','x64'),('linux','x64'),('linux','arm64')}
        require(len(rows)==3 and {h[:2] for h in hosts}==expected and
                re.fullmatch('[0-9a-f]{40}',rows[0]['revision']), 'incomplete hosted coverage')
    return dict(schema='fuya.fleet.1',reports=sorted(rows,key=host_key))


def compare_fleet(current, reference):
    require(reference['schema']==current['schema']=='fuya.fleet.1', 'unsupported CPU matrix')
    prior = fleet(reference['reports'])['reports']
    now = fleet(current['reports'])['reports']
    require([host_key(r) for r in now]==[host_key(r) for r in prior] and
            len(now[0]['samples'])==len(prior[0]['samples']), 'CPU, compiler, OS or trial count changed')
    issues = []
    for a,b in zip(now,prior):
        require([r['workers'] for r in cpu_rows(a['samples'][0][0])]==
                [r['workers'] for r in cpu_rows(b['samples'][0][0])], 'worker count changed')
        for name,cost in a['medians'].items():
            for k in ('median_ms','p99_ms'):
                baseline = b['medians'][name][k]
                if cost[k]>baseline*1.20:
                    issues.append(f"{host_key(a)[:2]} {name} {k}: {baseline} -> {cost[k]}")
    return issues


def gpu(reports):
    buckets = {}
    protocol = None
    binary = None
    for d in reports:
        p, m, h = d['protocol'], d['metrics'], d['host']
        require(d['schema']=='fuya.runtime.1' and d['valid'] is True and
                p['backend']==12 and p['scene']=='Court' and
                all(re.fullmatch('[a-fA-F0-9]{64}', v) for v in (p['content'], d['game'])),
                'unverified hardware capture')
        require(type(p['steps']) is bool and type(p['audit']) is bool and
                p['seconds']>=20 and p['bodies'] in (0,256,1024) and p['render']>0 and p['resolve']>0
                and p['preset'] and p['etw'] in ('off','1','2'), 'invalid workload')
        if protocol is None:
            protocol, binary = p, d['game']
        require(p==protocol and d['game']==binary, 'do not pool different builds or protocols')
        n = m['frames']
        require(type(n) is int and n>1 and n==m['native']==m['output']==m['timing']
                and n-1==m['activeOnly']==m['hudFrames']==m['segmentedFrames'],
                'missing native frame, HUD or command segment')
        for k in ('mean','low','p99','peak'):
            number(m[k], True)
        require(m['peak']>=m['p99'] and m['low']<=m['mean']+.001, 'invalid percentiles')
        for k in ('bursts','longest','over50','over100','fences50'):
            require(type(m[k]) is int and 0<=m[k]<n, 'invalid event count')
        require(m['over100']<=m['over50'] and bool(m['longest']>=2)==bool(m['bursts']),
                'invalid stall distribution')
        number(m['dropped'])
        adapter = h['gpu']
        require(adapter['vendor']>0 and adapter['device']>0 and adapter['model'] and h['cpu']['model']
                and h['cpu']['logical']>0, 'unknown CPU or GPU')
        identity = json.dumps(h, sort_keys=True, ensure_ascii=False)
        buckets.setdefault(identity, []).append(m)
    require(buckets, 'no hardware captures')
    groups = []
    for name, samples in sorted(buckets.items()):
        stats = {k:median(m[k] for m in samples) for k in
                 ('mean','low','p99','peak','over50','bursts','dropped','fences50')}
        stable = all(m['mean']>=60 and m['low']>=60 and m['p99']<=1000/60 and
                     m['bursts']==0 and m['dropped']==0 for m in samples)
        groups.append(dict(host=json.loads(name), median=stats, runs=len(samples), samples=samples,
                           maxStreak=max(m['longest'] for m in samples), stable60=stable))
    return dict(schema='fuya.matrix.1', protocol=protocol, game=binary, groups=groups)


def compare(current, reference):
    require(current['schema']==reference['schema']=='fuya.matrix.1' and
            current['protocol']==reference['protocol'], 'protocol mismatch')
    require(len(current['groups'])==len(reference['groups']), 'adapter set changed')
    issues = []
    for a,b in zip(current['groups'], reference['groups']):
        require(a['host']==b['host'] and a['runs']==b['runs'], 'host, driver or trial count changed')
        label = a['host']['gpu']['model']
        for k, ratio in [('mean', .95), ('low', .90), ('p99', 1.10)]:
            now, prior = a['median'][k], number(b['median'][k], True)
            if (now>ratio*prior if ratio>1 else now<ratio*prior):
                issues.append(f'{label} {k} {prior} -> {now}')
        for k in ('over50','bursts','fences50','dropped'):
            now, prior = a['median'][k], number(b['median'][k])
            if now>max(prior*1.2,prior+1):
                issues.append(f'{label} {k} {prior} -> {now}')
        if a['maxStreak']>max(b['maxStreak']*1.2,b['maxStreak']+1):
            issues.append(f"{label} streak {b['maxStreak']} -> {a['maxStreak']}")
        if b['stable60'] and not a['stable60']:
            issues.append(f'{label} lost stable 60')
    return issues


def recommend(matrix, inventory):
    """Resolve a previous local sweep against today's DXGI order. Never set a global preference."""
    require(matrix['schema']=='fuya.matrix.1' and not matrix.get('issues'), 'invalid baseline')
    require(not matrix['protocol'].get('systemTrace') and matrix['protocol']['etw']=='off',
            'use a matrix without ETW')
    rows = []
    for group in matrix['groups']:
        for sample in group['samples']:
            rows.append(dict(schema='fuya.runtime.1',valid=True,host=group['host'],metrics=sample,
                             game=matrix['game'],protocol=matrix['protocol']))
    audited = gpu(rows)
    require(audited['groups']==matrix['groups'], 'matrix summaries do not match the recorded runs')
    require(len({g['runs'] for g in audited['groups']})==1 and audited['groups'][0]['runs']>=3,
            'compare at least three trials per adapter')
    choices = []
    seen = set()
    for group in audited['groups']:
        host = group['host']
        card = host['gpu']
        key = (card['vendor'],card['device'])
        require(key not in seen and card['driver'] and card['driver']!='unknown'
                and card['model']!='unknown' and host['cpu']['model']!='unknown',
                'ambiguous or missing device identity')
        seen.add(key)
        matching = [r for r in inventory if r['host']==host]
        require(len(matching)==1, 'hardware, driver or OS changed, rerun the matrix')
        index = matching[0]['index']
        require(type(index) is int and 0<=index<=99999, 'invalid DXGI ordinal')
        m=group['median']
        rank=(not group['stable60'], -m['low'], m['p99'], group['maxStreak'], -m['mean'], key)
        choices.append((rank, dict(index=index, device=card, median=m, runs=group['runs'],
                                   stable60=group['stable60'], maxStreak=group['maxStreak'])))
    require(len(choices)==len(inventory) and len({c['index'] for _,c in choices})==len(choices),
            'adapter inventory changed, rerun the matrix')
    return min(choices, key=lambda pair: pair[0])[1]


def split_wait(start, end, first, last):
    """Wall-clock overlap, not GPU occupancy or a claim about preemption."""
    if first <= 0 or last < first or start <= 0 or end < start:
        return None
    before = max(0, min(end, first) - start)
    after = max(0, end - max(start, last))
    return before, end - start - before - after, after


def measure_controls(row, totals, state):
    # The native profile can coexist with older fixed-resolution archives.
    edge, output = int(row['render_edge']), int(row['resolve_edge'])
    if 'adaptive' not in totals:
        return
    adaptive = int(row['adaptive'])
    require(adaptive in (0,1) and adaptive==int(totals['adaptive']), 'profile changed')
    require(output==int(totals['resolve_edge']) and
            ((edge in (800,832,864) and output==1248) if adaptive else edge==int(totals['render_edge'])),
            'render dimensions changed outside policy')
    require(int(row['direct_fields'])<=int(row['field_copies']) and
            0<=int(row['direct_field_bytes'])<=int(row['direct_fields'])*65536, 'field routing')
    shared = int(row['gpu_shared'])
    busy = float(row['other_gpu_pct'])
    require(shared in (0,1) and (busy==-1 or 0<=busy<=100) and (not shared or busy>=0),
            'invalid GPU sample')
    changes, undo = int(row['scale_changes']),int(row['scale_undo'])
    require(changes==state.get('changes',0)+int(state.get('edge',edge)!=edge)
            and state.get('undo',0)<=undo<=changes and (adaptive or not changes), 'quality transition')
    state.update(edge=edge, minimum=min(edge,state.get('minimum',edge)), changes=changes, undo=undo,
                 shared=state.get('shared',0)+shared)


def measure_deadline(state, duration):
    duration = number(duration)
    if duration > 1000/60:
        state['run'] += 1
        state['runMs'] += duration
        state['overBudgetMs'] += duration-1000/60
        state['bursts'] += state['run']==2
        state['maxRunMs'] = max(state['maxRunMs'],state['runMs'])
        state['maxRun'] = max(state['maxRun'],state['run'])
    else:
        state['run'] = state['runMs'] = 0


def join_nodes(peaks, samples, hz):
    """Correlate the interval, not the last sample available at submission.

    WDDM statistics are window averages. These are contextual observations,
    not packet timings or attribution to a particular competing process.
    """
    points = sorted(peaks, key=lambda e:e['startQpc'])
    prev = 0
    count = covered = shared = 0
    cursor = 0
    for row in samples:
        if 'health_end_qpc' not in row:
            break
        a,b = int(row['health_start_qpc']),int(row['health_end_qpc'])
        node = int(row['app_node'])
        if b<=prev or node<0 or not a or b<=a:
            continue
        require(prev<=a, 'overlapping WDDM samples')
        prev = b
        busy, app = float(row['node_busy_pct']),float(row['node_process_pct'])
        require(0<=busy<=100 and 0<=app<=100, 'invalid node utilisation')
        count += 1
        covered += b-a
        shared += (b-a) if busy>=90 and busy-app>=30 else 0
        while cursor<len(points) and points[cursor]['endQpc']<=a:
            cursor += 1
        for item in points[cursor:]:
            if item['startQpc']>=b:
                break
            span=min(b,item['endQpc'])-max(a,item['startQpc'])
            if span<=0:
                continue
            item.setdefault('windows',[]).append(dict(start=a,end=b,node=node,overlapMs=span*1000/hz,
                  busyPct=busy,processPct=app,contextSwitches=int(row['node_switches']),
                  processSwitches=int(row['app_switches'])))
    return dict(samples=count,seconds=covered/hz,sharedSeconds=shared/hz) if count else None


def memory_windows(rows):
    # Deciles use medians so a stream swap or one allocator page fault cannot
    # determine either endpoint. Prefer one missing sample over a false zero.
    steady,heap={},{}
    errors=set()
    for r in rows:
        if 'heap_frame' not in r:
            return None
        if r['tag']!='lua':
            continue
        n=int(r['frame'])
        require(n>0 and int(r['failures'])==0, 'invalid memory sample')
        if not int(r['stream_pending']):
            steady[n]=tuple(number(int(r[k])) for k in ('private_bytes','mapped_bytes',
                             'owned_payload_bytes','decoded_bytes','trace_backlog_bytes'))
        request=int(r['heap_frame'])
        if not request or request in heap or request in errors:
            continue
        require(request<=n, 'future heap observation')
        if int(r['heap_error']):
            errors.add(request)
            continue
        if request in steady:
            sizes=tuple(number(int(r[k])) for k in ('heap_allocated','heap_committed','heap_reserved'))
            heap[request]=(*sizes,number(float(r['heap_elapsed_us'])))
    def describe(d,keys):
        if not d:
            return None
        result = dict(samples=len(d))
        for k,x in zip(keys,zip(*d.values())):
            m=len(x)//10
            result[k]=dict(peak=max(x),median=median(x),
                           delta=(median(x[-m:])-median(x[m:2*m])) if m else None)
        return result
    return dict(steady=describe(steady,['private','mapped','owned','decoded','backlog']),
                heap=describe(heap,['allocated','committed','reserved','sampleUs']),
                heapErrors=len(errors))


class FrameWork:
    """Disjoint CPU stage and chained miss counters. Keep constant space."""
    def __init__(self):
        self.n = self.chains = self.after_wait = self.record_physics = 0
        self.first = self.ten = self.startup_wait = self.submit = self.max_submit = 0.
        self.record5 = self.physics4 = self.pending_frames = self.calls = self.pending = 0
        self.previous = None
        self.pace = 0.
        self.wake = None
        self.run = 0

    def add(self, row):
        wall, present, record, update, wait = (
            number(float(row[k])) for k in ('wall_ms','present_ms','record_ms','physics_ms','fence_ms'))
        startup = number(float(row.get('startup_wait_ms',0)))
        submit = number(float(row.get('queue_submit_ms',0)))
        pace = number(float(row.get('pace_ms',0)))
        require(pace <= number(float(row.get('input_ms',0)))+.00001, 'pacing outside input')
        pending = int(row.get('pending_tick',0))
        scopes = int(row.get('bridge_scopes',0))
        require(startup <= present+.00001 and (not self.n or not startup), 'bad startup wait')
        require(submit <= record+.00001, 'queue submission is nested in recording')
        require(scopes >= 0 and not (scopes and int(row['native_only'])), 'native frame touched D3D11 state')
        require(pending in (0,1,2) and (not pending or int(row['ticks'])>0), 'unbounded tick backlog')
        if 'pace_target_ms' in row:
            target = number(float(row['pace_target_ms']))
            require(target <= 2.5 and (not pace or target), 'unexpected pacing request')
            if self.wake is None:
                self.wake = dict(requests=0,over1ms=0,maxLateMs=0.)
            if target:
                late = max(0.,pace-target)
                self.wake['requests'] += 1
                self.wake['over1ms'] += int(late>1)
                self.wake['maxLateMs'] = max(self.wake['maxLateMs'],late)
        self.pace += pace
        self.pending = pending
        self.pending_frames += int(pending > 0)
        self.submit += submit
        self.calls += number(int(row.get('scene_submits',0)))
        self.n += 1
        if self.n <= 10:
            self.ten += wall
        if self.n == 1:
            self.first, self.startup_wait = wall,startup
            return
        self.max_submit = max(self.max_submit,submit)
        self.run = self.run+1 if wall > 1000/60 else 0
        slow_record = record > 5
        slow_step = int(row['ticks']) > 0 and update > 4*int(row['ticks'])
        self.record5 += slow_record
        self.physics4 += slow_step
        if self.run == 2:
            self.chains += 1
            self.after_wait += self.previous[0] and self.previous[1]
            self.record_physics += self.previous[0] and slow_step
        self.previous = (slow_record,wait>3)

    def finish(self, totals):
        if 'startup_wait_ms' in totals:
            require(abs(self.first-float(totals['startup_ms']))<.00001 and
                    abs(self.startup_wait-float(totals['startup_wait_ms']))<.00001 and
                    abs(self.ten-float(totals['first_ten_ms']))<.00002 and
                    min(self.n,10)==int(totals['first_ten_frames']), 'startup coverage')
            require(abs(self.submit-float(totals['queue_submit_ms']))<(self.n+1)*.000001,
                    'submission coverage')
        require(self.n==int(totals['frames']) and self.chains==int(totals['bursts_60']), 'burst coverage')
        for key,value in [('pending_frames',self.pending_frames),('pending_tick',self.pending),
                          ('scene_submits',self.calls)]:
            if key in totals:
                require(value==int(totals[key]), 'summary mismatch: '+key)
        return dict(chains=self.chains,recordThenPhysics=self.record_physics,drawAfterWait=self.after_wait,
                    record5=self.record5,physics4=self.physics4,pendingFrames=self.pending_frames,
                    pending=self.pending,paceMs=self.pace,wake=self.wake,sceneSubmits=self.calls if 'scene_submits' in totals else None,
                    maxSubmitMs=self.max_submit if 'scene_submits' in totals else None,
                    startup=dict(firstMs=self.first,firstTenMs=self.ten,
                                 waitMs=self.startup_wait if 'startup_wait_ms' in totals else None))


def queue_intervals(row, start, prior_end, hz):
    """Calibrated GPU marker vs first DIRECT call. None denotes missing evidence."""
    names = ('qpc_submit','qpc_return','qpc_signal')
    if not any(k in row for k in names):
        return None
    require(all(k in row for k in names), 'incomplete queue markers')
    enter, leave, signal = (int(row[k]) for k in names)
    if not (enter or leave or signal) and not int(row.get('native_timing',0)):
        return None
    require(hz>0 and int(row['scene_submits'])>0 and
            0 < int(row['qpc_record']) <= enter <= leave <= int(row['qpc_present'])
            <= signal <= int(row['qpc_end']), 'unordered queue markers')
    # The GPU can begin before ExecuteCommandLists returns. Never infer
    # negative latency or extrapolate an unobserved previous interval.
    post = max(0,start-leave)
    preceding = min(post,max(0,prior_end-leave)) if prior_end else None
    return dict(firstCallMs=(leave-enter)*1000/hz, postReturnMs=post*1000/hz,
                previousMs=preceding*1000/hz if preceding is not None else None,
                gapMs=(post-preceding)*1000/hz if preceding is not None else None)


def capture(path):
    """Join delayed results by submission serial with bounded look-ahead."""
    import heapq
    from collections import Counter
    with (path/'summary.csv').open(encoding='utf-8-sig') as file:
        totals, = csv.DictReader(file)
    fields = ('native_only native_hud_draws native_hud_items native_hud_bytes native_hud_labels '
              'copy_batches copy_regions copy_waits copy_bytes native_texture_uploads mip_draws '
              'gpu_segments native_mesh_uploads field_reuse field_copies bridge_targets bridge_flushes').split()
    if 'adaptive' in totals:
        fields.extend(['direct_fields','direct_field_bytes'])
    stats, sums, hot = Counter(), Counter(), Counter()
    deadline, levels, controls = Counter(), Counter(), {}
    stages = FrameWork()
    recent, peaks = {}, []
    calls, queue, worst = {}, Counter(), []
    hz = int(totals['qpc_freq'])
    require(hz > 0, 'QPC unavailable')
    with (path/'frames.csv').open(encoding='utf-8-sig') as file, (path/'gpu.csv').open(encoding='utf-8-sig') as query:
        queries = iter(csv.DictReader(query))
        result = next(queries,None)
        prior = 0
        for n, f in enumerate(csv.DictReader(file), 1):
            require(n == int(f['frame']) and int(f['cold']) == (n==1), 'frame gap')
            require(not prior or int(f['qpc_begin'])==prior, 'clock gap')
            prior = int(f['qpc_end'])
            if 'qpc_submit' in f or 'qpc_signal' in f or 'qpc_return' in f:
                if queue_intervals(f,0,None,hz) is not None:
                    queue['marked'] += 1
                    calls[n] = f
            while result and int(result['observed_frame'])<=n:
                key = int(result['frame'])
                require(key < n and key not in recent and int(result['observed_frame'])==n, 'query ordering')
                if int(result['status'])==2:
                    stats['valid'] += 1
                    if int(result['gpu_start_qpc']) and int(result['gpu_end_qpc']) >= int(result['gpu_start_qpc']):
                        stats['calibrated'] += 1
                        recent[key]=result
                        if key in calls:
                            prev=recent.get(key-1)
                            same=prev and prev['calibration_qpc']==result['calibration_qpc']
                            end=int(prev['gpu_end_qpc']) if same else None
                            delta=queue_intervals(calls.pop(key),int(result['gpu_start_qpc']),end,hz)
                            result['intervals']=delta
                            queue['matched']+=1
                            if end:
                                queue['adjacent']+=1
                                gap=delta['gapMs']
                                if gap>1000/60:
                                    queue['overBudget']+=1
                                heapq.heappush(worst,(gap,key,delta))
                                if len(worst)>12:
                                    heapq.heappop(worst)
                result = next(queries,None)
            if n%32 == 0:
                recent={k:v for k,v in recent.items() if k>=n-32}
                calls={k:v for k,v in calls.items() if k>=n-32}
            for field in fields:
                value = int(f[field])
                require(value>=0, 'negative counter')
                sums[field] += value
                if n>1:
                    hot[field] += value
            direct = int(f['native_draws']) and int(f['native_output'])
            bridge = (int(f['bridge_targets']) or int(f['bridge_flushes']) or int(f['bridge_lists']) or
                      int(f.get('bridge_scopes',0)))
            require(bool(int(f['native_only'])) == bool(direct and not bridge), 'inconsistent bridge counter')
            stages.add(f)
            measure_controls(f,totals,controls)
            if n==1:
                continue
            levels[f['render_edge']]+=1
            measure_deadline(deadline,float(f['wall_ms']))
            stats['hud'] += int(f['native_hud_draws'])>0
            stats['split'] += int(f['gpu_segments'])>=2
            wall = float(f['wall_ms'])
            if wall>50:
                stats['over50'] += 1
            if not int(f['fence_reason']):
                continue
            a,b = int(f['wait_start_qpc']),int(f['wait_end_qpc'])
            src = int(f['fence_source'])
            require(int(f['qpc_draw']) <= a <= b <= int(f['qpc_record']) and 0<src<n, 'bad admission markers')
            stats['waits'] += 1
            data = recent.get(src)
            if data is None:
                stats['unknown'] += 1
                continue
            first,last = int(data['gpu_start_qpc']),int(data['gpu_end_qpc'])
            parts = split_wait(a,b,first,last)
            require(parts is not None, 'invalid calibration')
            values = [v*1000/hz for v in parts]
            stats['joined'] += 1
            stats['endsAfterWait1ms'] += last>b+hz/1000
            if b-a >= hz/60:
                stats['lateWaits'] += 1
                for k,v in zip(('beforeMs','overlapMs','afterMs'),values):
                    stats[k] += v
            entry = dict(frame=n, source=src, wallMs=wall, waitMs=(b-a)*1000/hz, startQpc=a, endQpc=b,
                         gpuMs=float(data['gpu_ms']), beforeMs=values[0], overlapMs=values[1],
                         afterMs=values[2], calibrationQpc=int(data['calibration_qpc']))
            if 'intervals' in data:
                entry['queue']=data['intervals']
            heapq.heappush(peaks, (b-a, n, entry))
            if len(peaks)>12:
                heapq.heappop(peaks)
    require(result is None and n==int(totals['frames']), 'incomplete frames or queries')
    require(all(sums[k]==int(totals[k]) for k in fields), 'frame sums disagree with summary')
    for k,v in [('hud_frames',stats['hud']),('segmented_frames',stats['split']),
                ('active_native_only',hot['native_only']),('active_bridge_flushes',hot['bridge_flushes']),
                ('gpu_valid',stats['valid']),('over50',stats['over50'])]:
        require(v==int(totals[k]), 'incorrect '+k)
    if controls:
        for key,field in [('minimum','low_edge'),('changes','scale_changes'),('undo','scale_undo'),
                          ('shared','shared_frames')]:
            require(controls[key]==int(totals[field]), 'policy summary mismatch: '+field)
    require(deadline['maxRun']==int(totals['longest_60']) and deadline['bursts']==int(totals['bursts_60']),
            'deadline mismatch')
    longest=[item for _,_,item in sorted(peaks, reverse=True)]
    with (path/'gpu.csv').open(encoding='utf-8-sig') as query:
        nodes=join_nodes(longest,csv.DictReader(query),hz)
    memory = None
    if (path/'memory.csv').exists():
        with (path/'memory.csv').open(encoding='utf-8-sig') as file:
            memory=memory_windows(csv.DictReader(file))
    if queue:
        require(queue['matched']==stats['calibrated'] and queue['marked']==n,'queue coverage')
        # Missing readbacks at shutdown and calibration boundaries provide
        # no evidence of the gap. Never count these frames as zero-delay.
        queue['available']=bool(queue['adjacent'])
        queue['unmatched']=queue['marked']-queue['matched']
        queue['adjacentCoverage']=queue['adjacent']/max(1,n-1)
        queue['overBudget']=queue.get('overBudget',0) if queue['adjacent'] else None
    return dict(schema='fuya.wait.1', frames=n,
                queue=dict(**queue,largest=[dict(frame=i,**v) for _,i,v in sorted(worst,reverse=True)]) if queue else None, counters=sums, active=hot, stats=stats, memory=memory,
                deadline=deadline, levels=levels, controls=controls, stages=stages.finish(totals),
                longest=longest, nodes=nodes)


def trace_window(path, target, out):
    """Write a small local Trace Event recording, with one common QPC epoch."""
    require(target>0, 'provide a positive frame number')
    sources = [path/name for name in ('frames.csv','gpu.csv','summary.csv')]
    require(out.resolve() not in [s.resolve() for s in sources] and out.suffix=='.json',
            'use a separate JSON trace file')
    lo,hi=max(1,target-60),target+60
    def window(file):
        with file.open(encoding='utf-8-sig') as f:
            for row in csv.DictReader(f):
                n=int(row['frame'])
                if lo<=n<=hi:
                    yield row
                if n>hi+32:
                    break
    events=[]
    found=False
    with sources[2].open(encoding='utf-8-sig') as f:
        totals,=csv.DictReader(f)
    hz=number(int(totals['qpc_freq']),True)
    # Keep absolute time in integer ticks until the final conversion.
    rows=list(window(sources[0]))
    require(rows and len(rows)<=121,'invalid frame sequence')
    first = int(rows[0]['qpc_begin'])
    def us(dt):
        return dt*1000000/hz
    for tid,name in enumerate(['Frame','CPU stages','Admission','GPU clock','Node utilisation','DIRECT submission','After CPU return','GPU marker gap'],1):
        events.append(dict(ph='M',pid=1,tid=tid,name='thread_name',args=dict(name=name)))
    def span(tid,name,a,b,**args):
        if a>0 and b>a:
            events.append(dict(ph='X',cat='Fuya',pid=1,tid=tid,name=name,
                               ts=us(a-first),dur=us(b-a),args=args))
    for r in rows:
        n=int(r['frame'])
        found |= n==target
        pts=[int(r['qpc_'+k]) for k in ('begin','input','assets','update','draw','record','present','end')]
        require(pts==sorted(pts),'unordered frame markers')
        span(1,'Frame '+str(n),pts[0],pts[-1],edge=int(r['render_edge']),ticks=int(r['ticks']),
             drawCalls=int(r['draws']),triangles=int(r['triangles']),reload=int(r['reload']))
        for a,b,label in zip(pts,pts[1:],('Trace / loop','Input','Streaming','Update','Begin','Record','Present')):
            span(2,label,a,b,frame=n)
        if 'qpc_submit' in r:
            span(6,'First ExecuteCommandLists',int(r['qpc_submit']),int(r['qpc_return']),frame=n)
            span(6,'Tail and signal',int(r['qpc_present']),int(r['qpc_signal']),frame=n)
        if int(r['fence_reason']):
            span(3,'Wait for '+r['fence_source'],int(r['wait_start_qpc']),int(r['wait_end_qpc']),
                 frame=n,source=int(r['fence_source']))
    require(found,'target frame not in capture')
    previous=0
    submitted={int(r['frame']):r for r in rows}
    previous_gpu=None
    for r in window(sources[1]):
        if int(r['status'])!=2:
            continue
        span(4,'GPU '+r['frame'],int(r['gpu_start_qpc']),int(r['gpu_end_qpc']),
             opaqueMs=float(r['solid_ms']),shadowMs=float(r['shadow_ms']),
             foliageMs=float(r['foliage_ms']),postMs=float(r['post_ms']))
        n=int(r['frame'])
        if n in submitted and 'qpc_return' in submitted[n] and int(r['gpu_start_qpc']):
            leave=int(submitted[n]['qpc_return'])
            start=int(r['gpu_start_qpc'])
            span(7,'Return to first GPU marker',leave,start,frame=n)
            if (previous_gpu and int(previous_gpu['frame'])==n-1 and
                    previous_gpu['calibration_qpc']==r['calibration_qpc'] and int(previous_gpu['gpu_end_qpc'])):
                span(8,'After previous GPU marker and return',max(leave,int(previous_gpu['gpu_end_qpc'])),start,frame=n)
        previous_gpu=r
        stamp=int(r.get('health_end_qpc',0))
        if stamp>=first and stamp>previous and int(r['app_node'])>=0:
            events.append(dict(ph='C',pid=1,tid=5,ts=us(stamp-first),name='Node '+r['app_node'],
                               args=dict(process=float(r['node_process_pct']),node=float(r['node_busy_pct']))))
            previous=stamp
    out.parent.mkdir(parents=True,exist_ok=True)
    out.write_text(json.dumps(dict(traceEvents=events),allow_nan=False),encoding='utf-8')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--out',type=Path,required=True)
    ap.add_argument('--cpu',type=Path)
    ap.add_argument('--suite',type=Path,help='Directory of the three Release portable test executables')
    ap.add_argument('--fleet',type=Path,nargs='+',help='Validate and combine CPU suite JSON files')
    ap.add_argument('--hosted',action='store_true',help='Require Linux x64/ARM64 and Windows x64')
    ap.add_argument('--frames',type=Path)
    ap.add_argument('--around',type=int,help='Export a Perfetto-compatible JSON window around this frame')
    ap.add_argument('--repeat',type=int,choices=range(1,16),default=3)
    ap.add_argument('--gpu',type=Path,nargs='+')
    ap.add_argument('--recommend',type=Path)
    ap.add_argument('--inventory',type=Path)
    ap.add_argument('--reference',type=Path)
    ap.add_argument('--strict60',action='store_true')
    a = ap.parse_args()
    require(bool(a.inventory)==bool(a.recommend), 'recommendation requires a live device inventory')
    require((not a.hosted or a.fleet) and (not a.strict60 or a.gpu) and
            (not a.reference or a.gpu or a.fleet) and
            sum(map(bool,(a.cpu,a.frames,a.gpu,a.recommend,a.suite,a.fleet)))==1,
            'select one benchmark')
    issues = []
    if a.around is not None:
        require(a.frames is not None, '--around requires --frames')
        trace_window(a.frames,a.around,a.out)
        return
    if a.recommend:
        require(a.out.resolve() not in (a.recommend.resolve(),a.inventory.resolve()), 'never replace inputs')
        result = recommend(json.loads(a.recommend.read_text(encoding='utf-8-sig')),
                           json.loads(a.inventory.read_text(encoding='utf-8-sig')))
    elif a.frames:
        result = capture(a.frames)
        print('Frames',result['frames'],'counters',dict(result['stats']))
    elif a.suite:
        result = suite(a.suite,a.repeat)
    elif a.fleet:
        require(a.out.resolve() not in [v.resolve() for v in a.fleet], 'never replace inputs')
        result = fleet((json.loads(v.read_text(encoding='utf-8-sig')) for v in a.fleet),a.hosted)
        if a.hosted:
            first = result['reports'][0]
            require(first['source']==portable_source() and
                    first['revision']==os.environ.get('GITHUB_SHA',first['revision']),
                    'reports do not match this checkout')
        if a.reference:
            require(a.reference.resolve()!=a.out.resolve(), 'never replace the reference')
            issues = compare_fleet(result,json.loads(a.reference.read_text(encoding='utf-8-sig')))
        result['issues'] = issues
    elif a.cpu:
        result = cpu(a.cpu,a.repeat)
    else:
        require(len({v.resolve() for v in a.gpu})==len(a.gpu), 'duplicate capture')
        result = gpu(json.loads(v.read_text(encoding='utf-8-sig')) for v in a.gpu)
        for r in result['groups']:
            print(r['host']['gpu']['model'],r['runs'],r['median'],'stable60',r['stable60'])
        if a.reference:
            require(a.reference.resolve()!=a.out.resolve(), 'never replace the reference')
            issues = compare(result,json.loads(a.reference.read_text(encoding='utf-8-sig')))
        if a.strict60 and not all(v['stable60'] for v in result['groups']):
            issues.append('60 Hz budget exceeded')
        result['issues'] = issues
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False), encoding='utf-8')
    if a.fleet:
        lines = ['### Fuya CPU workloads · Release, milliseconds per measured batch',
                 '|OS / ISA|Case|Trials|Median|P99|','|---|---|---:|---:|---:|']
        for r in result['reports']:
            for case,t in r['medians'].items():
                label = ' / '.join(host_key(r)[:2])
                lines.append(f"|{label}|{case}|{len(r['samples'])}|{t['median_ms']:.3f}|{t['p99_ms']:.3f}|")
        print('\n'.join(lines))
        if os.environ.get('GITHUB_STEP_SUMMARY'):
            with open(os.environ['GITHUB_STEP_SUMMARY'],'a',encoding='utf-8') as f:
                print('\n'.join(lines),file=f)
    if a.cpu and os.environ.get('GITHUB_STEP_SUMMARY'):
        with open(os.environ['GITHUB_STEP_SUMMARY'],'a',encoding='utf-8') as f:
            print('### Fuya scheduling · median of',a.repeat,'runs',file=f)
            print('|Mode|Workers|Median (ms)|P99 (ms)|\n|---|---:|---:|---:|',file=f)
            for r in result['medians']:
                print(f"|{r['mode']}|{r['workers']}|{r['median_ms']:.3f}|{r['p99_ms']:.3f}|",file=f)
    if issues:
        raise SystemExit('\n'.join(issues))


if __name__ == '__main__':
    main()
