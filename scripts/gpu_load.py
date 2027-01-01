"""Stream a D3D12 contention audit. Use QPC, never wall-clock timestamps."""
import argparse
import csv
import json
import math
import sys
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def frames(stream, job, summary):
    table = csv.reader(stream)
    fields = next(table)
    keys = ('frame', 'qpc_begin', 'qpc_end', 'qpc_freq', 'cold', 'adapter_index')
    indices = [fields.index(k) for k in keys]
    n = start = last = 0
    for n, row in enumerate(table, 1):
        frame, begin, end, hz, cold, adapter = (int(row[j]) for j in indices)
        require(frame == n and end > begin and (n == 1 or begin == last)
                and cold == int(n == 1), f'game frame {n}: gap or invalid interval')
        require(hz == job['qpcHz'] and adapter == job['adapter'],
                f'game frame {n}: clock or adapter changed')
        if n == 2:
            start = begin
        last = end
    require(n > 1 and n == int(summary['frames']) and n-1 == int(summary['active_frames']),
            'game active frame count does not reconcile')
    require(job['firstQpc'] <= start < last <= job['endQpc'],
            'fixture does not cover the full active game window')
    return start, last


def packets(stream, job, start, end):
    rate, hz = job['hertz'], job['qpcHz']
    first, slot, n = job['startQpc'], -1, 0
    require(8 <= rate <= 60 and hz > 0 and 1 <= job['draws'] <= 96, 'invalid fixture settings')
    last, previous, largest_gap = start, first, 0
    observations = [first, first]
    submitted = duration = 0
    for n, row in enumerate(csv.DictReader(stream), 1):
        index = int(row['slot'])
        due, begin, done = (int(row[k]) for k in ('qpc_due', 'qpc_submit', 'qpc_observed'))
        gpu = float(row['gpu_ms'])
        require(slot < index == slot + int(row['skipped']) + 1 and
                int(row['draws']) == job['draws'], f'packet {n}: invalid slot or layers')
        require(due == first + (index*hz + rate-1)//rate and
                previous <= begin < done <= job['endQpc'] and begin >= due and
                observations[n%2] <= begin and observations[(n-1)%2] <= done and
                math.isfinite(gpu) and gpu > 0, f'packet {n}: invalid timing')
        if n == 1:
            require(begin == job['firstQpc'], 'first submission does not match fixture')
        if start <= begin < end:
            submitted += 1
            duration += gpu
            largest_gap = max(largest_gap, begin-last)
            last = begin
        observations[n%2] = done
        previous, slot = begin, index
    require(n == job['packets'] and n*job['draws'] == job['layers']
            and slot+1 <= job['slots'] == n+job['skipped']
            and job['slots'] <= job['maxSeconds']*rate
            and (slot+1 == job['slots'] or job['slots'] == job['maxSeconds']*rate),
            'packet totals do not reconcile')
    require(submitted > 0, 'no active submissions')
    largest_gap = max(largest_gap, end-last)
    seconds = (end-start)/hz
    actual = submitted/seconds
    return dict(seconds=seconds, packets=submitted, draws=job['draws'], hertz=rate,
                layers=submitted*job['draws'], actualHz=actual, layersPerSecond=actual*job['draws'],
                deviationPct=100*abs(actual/rate-1), maxGapMs=1000*largest_gap/hz,
                meanGpuMs=duration/submitted)


def nodes(stream, job, start, end):
    # Report only complete samples inside the active game interval.
    last, ticks = job['startQpc'], 0
    app_time = node_time = 0
    for n, row in enumerate(csv.DictReader(stream), 1):
        lo, hi = int(row['qpc_begin']), int(row['qpc_end'])
        require(last == lo < hi, f'node sample {n}: gap')
        last = hi
        if lo >= start and hi <= end:
            app, total = float(row['app_pct']), float(row['total_pct'])
            if int(row['node']) >= 0 and 0 <= app <= 100 and 0 <= total <= 100:
                ticks += hi-lo
                app_time += app*(hi-lo)
                node_time += total*(hi-lo)
    require(last == job['endQpc'], 'truncated node telemetry')
    return dict(observedSeconds=ticks/job['qpcHz'], meanAppPct=app_time/ticks if ticks else None,
                meanNodePct=node_time/ticks if ticks else None)


def validate(job, summary, game, work, samples, tolerance, reference=None):
    require(job['schema'] == 'fuya.load.1' and job['reason'] in ('stop', 'limit'),
            'fixture abandoned or unknown version')
    require(int(summary['backend']) == 12 and int(summary['software']) == 0,
            'game did not render on hardware DX12')
    for src, key in [('gpu_vendor', 'vendor'), ('gpu_device', 'device'),
                     ('adapter_index', 'adapter'), ('qpc_freq', 'qpcHz')]:
        require(int(summary[src]) == job[key], f'{src} differs between game and fixture')
    start, end = frames(game, job, summary)
    info = dict(schema='fuya.contention.1', tolerancePct=tolerance, startQpc=start, endQpc=end,
                **{k:job[k] for k in ('adapter','vendor','device','luidHigh','luidLow','width','height','qpcHz')},
                **packets(work, job, start, end), **nodes(samples, job, start, end))
    issues = []
    if info['deviationPct'] > tolerance:
        issues.append(f"delivered {info['actualHz']:.3f} Hz, requested {info['hertz']} Hz")
    if reference is not None:
        require(reference['schema'] == info['schema'] and reference['valid'] is True, 'invalid reference')
        for key in ('vendor','device','luidHigh','luidLow','width','height','qpcHz','draws','hertz'):
            require(info[key] == reference[key], f'reference mismatch: {key}')
        info['differencePct'] = 100*abs(info['layersPerSecond']/reference['layersPerSecond']-1)
        if info['differencePct'] > tolerance:
            issues.append(f"delivered work differs by {info['differencePct']:.3f}% versus reference")
    return dict(info, valid=not issues, issues=issues)


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def inspect(directory, runtime, tolerance, reference):
    path = directory/'load-audit.json'
    if reference:
        require(path.resolve() != reference.resolve(), 'cannot overwrite reference')
    try:
        require(math.isfinite(tolerance) and 0 <= tolerance <= 10, 'tolerance out of range')
        with (runtime/'summary.csv').open(encoding='utf-8-sig') as stream:
            summary, = csv.DictReader(stream)
        with (runtime/'frames.csv').open(encoding='utf-8-sig') as game, \
             (directory/'packets.csv').open(encoding='utf-8-sig') as work, \
             (directory/'nodes.csv').open(encoding='utf-8-sig') as samples:
            info = validate(read(directory/'load.json'), summary, game, work, samples, tolerance,
                            read(reference) if reference else None)
    except (KeyError, ValueError, OSError, IndexError, TypeError, StopIteration, csv.Error, ArithmeticError) as error:
        info = dict(schema='fuya.contention.1', valid=False, issues=[f'{type(error).__name__}: {error}'])
    path.write_text(json.dumps(info, allow_nan=False, indent=2), encoding='utf-8')
    if not info['valid']:
        raise SystemExit('; '.join(info['issues']))


def selftest():
    # Synthetic timing fixtures; no performance claims.
    from io import StringIO
    job = dict(schema='fuya.load.1',reason='stop',hertz=10,startQpc=0,firstQpc=1,endQpc=500,
               vendor=2,device=3,adapter=0,luidHigh=0,luidLow=123,width=960,height=540,qpcHz=1000,
               packets=5,layers=10,draws=2,slots=5,skipped=0,maxSeconds=1)
    summary = dict(backend=12,software=0,gpu_vendor=2,gpu_device=3,adapter_index=0,
                   qpc_freq=1000,frames=3,active_frames=2)
    game = ('frame,qpc_begin,qpc_end,qpc_freq,cold,adapter_index\n'
            '1,10,100,1000,1,0\n2,100,200,1000,0,0\n3,200,400,1000,0,0\n')
    work = ('slot,qpc_due,qpc_submit,qpc_observed,skipped,gpu_ms,draws\n' +
            ''.join(f'{i},{i*100},{i*100+1},{i*100+10},0,2,2\n' for i in range(5)))
    nodes_csv = ('qpc_begin,qpc_end,node,app_pct,total_pct\n'
                 '0,100,0,20,30\n100,400,0,30,65\n400,500,0,5,5\n')

    def run(j=job, g=game, w=work, ref=None):
        return validate(j, summary, StringIO(g), StringIO(w), StringIO(nodes_csv), 2.5, ref)

    proof = run()
    require(proof['valid'] and proof['actualHz']==10 and proof['packets']==3 and
            proof['meanAppPct']==30 and run(ref=proof)['differencePct']==0, 'window audit failed')
    for params in [dict(j=dict(job, adapter=1)),dict(j=dict(job, endQpc=399)),
                   dict(g=game.replace('3,200','3,205')),dict(w=work.replace('1,100','1,99')),
                   dict(ref=dict(proof, draws=3))]:
        try:
            run(**params)
        except ValueError:
            continue
        raise RuntimeError('accepted a mismatched fixture')
    require(not run(ref=dict(proof,layersPerSecond=10))['valid'], 'accepted wrong throughput')


if __name__ == '__main__':
    if sys.argv[1:] == ['--selftest']:
        selftest()
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument('directory', type=Path)
        parser.add_argument('runtime', type=Path)
        parser.add_argument('tolerance', type=float)
        parser.add_argument('--reference', type=Path)
        args = parser.parse_args()
        inspect(args.directory,args.runtime,args.tolerance,args.reference)
