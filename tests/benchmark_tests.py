"""Protocol regressions using deliberately small synthetic fixtures."""
import importlib.util
import unittest
from pathlib import Path

module = Path(__file__).resolve().parents[1] / 'scripts' / 'benchmark.py'
spec = importlib.util.spec_from_file_location('bench', module)
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


def fixture():
    return dict(schema='fuya.runtime.1', version='test', game='A'*64, valid=True,
                protocol=dict(scene='Court', content='B'*64, seconds=60, bodies=1024,
                              steps=True, audit=False, render=864, resolve=1248,
                              backend=12, preset='fixed', etw='off'),
                host=dict(cpu=dict(model='Example', arch='x64', logical=8), platform='win',
                          gpu=dict(vendor=1, device=2, model='Card', driver='test')),
                metrics=dict(frames=4801, native=4801, output=4801, timing=4801,
                             activeOnly=4800, hudFrames=4800, segmentedFrames=4800,
                             mean=80, p99=15, low=62, peak=20, bursts=0, longest=1,
                             over100=0, over50=0, dropped=0, fences50=0))


class Benchmarks(unittest.TestCase):
    def test_queue_markers_do_not_bill_preceding_work_to_the_driver(self):
        self.assertTrue(hasattr(bench,'queue_intervals'))
        # In one frame the previous GPU work extends 6 ms past CPU return.
        # Only 4 ms is unexplained between the marked GPU intervals.
        row=dict(qpc_record=10,qpc_present=21,qpc_end=25,qpc_submit=12,
                 qpc_return=14,qpc_signal=24,scene_submits=2)
        self.assertEqual(bench.queue_intervals(row,24,20,1000),
                         dict(firstCallMs=2,postReturnMs=10,previousMs=6,gapMs=4))
        self.assertEqual(bench.queue_intervals(row,16,None,1000)['gapMs'],None)
        self.assertEqual(bench.queue_intervals(row,13,9,1000)['postReturnMs'],0)
        self.assertIsNone(bench.queue_intervals({},24,20,1000))
        for k,v in [('qpc_submit',9),('qpc_return',23),('qpc_signal',20),('scene_submits',0)]:
            with self.assertRaises(ValueError):
                bench.queue_intervals(dict(row,**{k:v}),24,20,1000)
        with self.assertRaises(ValueError):
            bench.queue_intervals(dict(qpc_submit=11),24,20,1000)

    def test_frame_work_excludes_cold_wait_and_counts_only_streak_entries(self):
        s=bench.FrameWork()
        row=dict(physics_ms=1.2,ticks=1,record_ms=1.6,wall_ms=11,present_ms=.5,input_ms=.3,
                 startup_wait_ms=0,queue_submit_ms=.1,fence_ms=6,bridge_scopes=0,native_only=1)
        s.add(dict(row,wall_ms=54,present_ms=33,startup_wait_ms=32,queue_submit_ms=0))
        s.add(dict(row,wall_ms=19,record_ms=6))
        s.add(dict(row,wall_ms=22,physics_ms=10,ticks=2))
        s.add(dict(row,wall_ms=20))
        s.add(row)
        total=dict(frames=5,startup_ms=54,first_ten_ms=126,first_ten_frames=5,
                   startup_wait_ms=32,queue_submit_ms=.4,bursts_60=1)
        q=s.finish(total)
        self.assertEqual((q['chains'],q['recordThenPhysics'],q['drawAfterWait']),(1,1,1))
        self.assertEqual((q['record5'],q['physics4'],q['startup']['firstTenMs']),(1,1,126))
        for k in ('startup_wait_ms','first_ten_ms','first_ten_frames','queue_submit_ms','bursts_60'):
            with self.assertRaises(ValueError):
                s.finish(dict(total,**{k:1234}))
        for k,v in [('queue_submit_ms',2.7),('startup_wait_ms',.1),('record_ms',float('nan')),('bridge_scopes',1)]:
            with self.assertRaises(ValueError):
                s.add(dict(row,**{k:v}))

    def test_tick_backlog_is_bounded_and_counts_frames(self):
        s=bench.FrameWork()
        row=dict(physics_ms=1,ticks=1,record_ms=1,wall_ms=10,present_ms=.5,fence_ms=6)
        s.add(row)
        s.add(dict(row,pending_tick=2))
        s.add(dict(row,pending_tick=1))
        total=dict(frames=3,bursts_60=0,pending_tick=1,pending_frames=2)
        self.assertEqual(s.finish(total)['pendingFrames'],2)
        for pending,ticks in [(3,1),(-1,1),(2,0)]:
            with self.assertRaises(ValueError):
                s.add(dict(row,pending_tick=pending,ticks=ticks))
        with self.assertRaises(ValueError):
            s.finish(dict(total,pending_frames=3))

    def test_pacing_is_part_of_input_time(self):
        s=bench.FrameWork()
        row=dict(physics_ms=1,ticks=1,record_ms=1,wall_ms=10,present_ms=.5,fence_ms=5,input_ms=2)
        s.add(row)
        s.add(dict(row,pace_ms=1.5))
        total=dict(frames=2,bursts_60=0)
        with self.assertRaises(ValueError):
            s.add(dict(row,pace_ms=2.1))
        self.assertEqual(s.finish(total)['paceMs'],1.5)

    def test_scheduler_jitter_is_not_early_wakeup(self):
        s=bench.FrameWork()
        row=dict(physics_ms=1,ticks=1,record_ms=1,wall_ms=13,present_ms=.5,fence_ms=1,input_ms=8)
        s.add(row)
        s.add(dict(row,pace_ms=1,pace_target_ms=2))
        s.add(dict(row,pace_ms=6,pace_target_ms=2))
        total=dict(frames=3,bursts_60=0)
        for t in (-1,3,0):
            with self.assertRaises(ValueError):
                s.add(dict(row,pace_ms=1,pace_target_ms=t))
        stats=s.finish(total)['wake']
        self.assertEqual((stats['requests'],stats['over1ms'],stats['maxLateMs']),(2,1,4))

    def test_wait_interval_join(self):
        # Wait [100,160] overlaps only the middle 30 ticks of GPU [120,150].
        self.assertEqual(bench.split_wait(100,160,120,150), (20,30,10))
        self.assertEqual(bench.split_wait(100,160,30,60), (0,0,60))
        self.assertEqual(bench.split_wait(100,160,70,170), (0,60,0))
        self.assertEqual(bench.split_wait(100,160,190,220), (60,0,0))
        self.assertIsNone(bench.split_wait(100,160,0,0))
        self.assertIsNone(bench.split_wait(160,100,100,160))

    def test_protocol_changes_fail_closed(self):
        for key, value in [('steps', False), ('bodies', 256), ('content', 'C'*64), ('etw','2')]:
            row = fixture()
            row['protocol'][key] = value
            with self.assertRaises(ValueError):
                bench.gpu([fixture(), row])

    def test_selection_uses_device_not_ordinal_or_mean(self):
        a,b = fixture(),fixture()
        b['host']['gpu'].update(device=4,model='Other')
        b['metrics'].update(mean=99,low=51,p99=19,bursts=8,longest=7)
        matrix=bench.gpu([a,b]*3)
        inv=[dict(index=0,host=b['host']),dict(index=3,host=a['host'])]
        self.assertEqual(bench.recommend(matrix, inv)['index'],3)
        inv[1]['index']=1
        self.assertEqual(bench.recommend(matrix, inv)['index'],1)
        with self.assertRaises(ValueError):
            bench.recommend(matrix, inv[:1])
        with self.assertRaises(ValueError):
            bench.recommend(bench.gpu([a,b]), inv)
        matrix['groups'][0]['median']['low']=999
        with self.assertRaises(ValueError):
            bench.recommend(matrix, inv)

    def test_budget_and_controller(self):
        from collections import Counter
        state=Counter()
        for t in (20,22,12,200,10,17,18,20):
            bench.measure_deadline(state,t)
        self.assertEqual((state['bursts'],state['maxRun'],state['maxRunMs']), (2,3,200))
        totals=dict(render_edge=864,resolve_edge=1248,adaptive=1)
        row=dict(**totals,field_copies=1,direct_fields=1,direct_field_bytes=4096,
                 scale_changes=0,scale_undo=0,gpu_shared=0,other_gpu_pct=-1)
        controls={}
        bench.measure_controls(row,totals,controls)
        for k,v in [('gpu_shared',1), ('direct_fields',2), ('resolve_edge',1152),
                    ('render_edge',768), ('render_edge',800), ('adaptive',0), ('scale_undo',1)]:
            with self.assertRaises(ValueError):
                bench.measure_controls(dict(row,**{k:v}),totals,controls)
        bench.measure_controls(dict(row,render_edge=800,scale_changes=1),totals,controls)
        self.assertEqual(controls['minimum'],800)

    def test_windows(self):
        p = [dict(startQpc=175,endQpc=300),dict(startQpc=490,endQpc=600)]
        sample = dict(health_start_qpc=100,health_end_qpc=200,app_node=2,node_busy_pct=95,
                      node_process_pct=22,node_switches=20,app_switches=7)
        second = dict(sample,health_start_qpc=200,health_end_qpc=320)
        r=bench.join_nodes(p,[sample,sample,second],1000)
        self.assertEqual((r['samples'],r['sharedSeconds']), (2,.22))
        self.assertEqual([x['overlapMs'] for x in p[0]['windows']],[25,100])
        self.assertNotIn('windows',p[1])
        self.assertIsNone(bench.join_nodes([], [{}], 1000))

    def test_memory_distinguishes_failed_samples_and_repeats(self):
        row=dict(tag='lua',frame=1,failures=0,stream_pending=0,private_bytes=120,mapped_bytes=9,
                 owned_payload_bytes=4,decoded_bytes=64,trace_backlog_bytes=0,heap_frame=0,
                 heap_error=0,heap_allocated=12,heap_committed=64,heap_reserved=200,heap_elapsed_us='3403.600000')
        result=bench.memory_windows([row,dict(row,frame=3,heap_frame=1),dict(row,frame=4,heap_frame=1),
                                     dict(row,frame=5,heap_frame=3,heap_error=50,stream_pending=1)])
        self.assertEqual((result['steady']['samples'],result['heap']['samples'],result['heapErrors']), (3,1,1))
        self.assertEqual(result['heap']['sampleUs']['median'],3403.6)
        for bad in ('-0.1','nan','inf',''):
            with self.assertRaises(ValueError):
                bench.memory_windows([dict(row,heap_frame=1,heap_elapsed_us=bad)])
        self.assertIsNone(result['heap']['allocated']['delta'])
        self.assertIsNone(bench.memory_windows([dict(frame=1)]))

    def test_coverage(self):
        for key, value in [('native', 4799), ('mean', float('nan')), ('p99', 0),
                           ('over50', -1), ('peak', 2), ('activeOnly', 4799),
                           ('segmentedFrames', 10), ('hudFrames', 100)]:
            row = fixture()
            row['metrics'][key] = value
            with self.assertRaises(ValueError):
                bench.gpu([row])

    def test_repetitions_and_device_identity(self):
        group = [fixture() for _ in range(3)]
        group[0]['metrics'].update(p99=19, peak=110, over50=1, over100=1, bursts=1, longest=3)
        result = bench.gpu(group)
        self.assertEqual(result['groups'][0]['median']['p99'], 15)
        self.assertFalse(result['groups'][0]['stable60'])
        self.assertEqual(result['groups'][0]['maxStreak'], 3)
        a = bench.gpu([fixture()])
        b = fixture()
        b['host']['gpu']['driver'] = 'other'
        with self.assertRaises(ValueError):
            bench.compare(bench.gpu([b]), a)
        b = fixture()
        b['metrics'].update(low=50, bursts=4, longest=7)
        self.assertTrue(bench.compare(bench.gpu([b]), a))
        self.assertFalse(bench.compare(a, a))

    def test_cpu_results_must_match(self):
        sample = 'schema,platform,arch,logical,mode,workers,items,rounds,visible,median_ms,p95_ms,p99_ms,max_ms,submitted,inlined\n'
        for i, mode in enumerate(['serial', 'one', 'auto']):
            sample += f'1,linux,x64,4,{mode},{i},65536,120,149455,1,2,3,4,0,0\n'
        self.assertEqual(bench.cpu_rows(sample)[-1]['p99_ms'], 3)
        for text in [sample.replace('149455','0'), sample.replace('auto','serial'),
                     sample.replace('1,2,3,4', '1,2,1,4'), sample.replace('1,2,3,4','1,2,nan,4')]:
            with self.assertRaises(ValueError):
                bench.cpu_rows(text)


class PortableSuite(unittest.TestCase):
    # Synthetic protocol fixtures. The executable results are verified by CI.
    @staticmethod
    def sample(os='linux', arch='x64', ms=1):
        header='schema,platform,arch,logical,mode,workers,items,rounds,visible,median_ms,p95_ms,p99_ms,max_ms,submitted,inlined\n'
        rows=''.join(f'1,{os},{arch},4,{mode},{i},65536,120,149455,{ms},2,3,4,0,0\n'
                     for i,mode in enumerate(['serial','one','auto']))
        return [header+rows,'1,graph,128,120,512,1,2,3,4','1,surface,16384,120,345120,1,2,3,4']

    def report(self, os='linux', arch='x64', ms=1):
        return dict(schema='fuya.portable.1', revision='f'*40, source='a'*64,
                    host=dict(platform=os,arch=arch,logical=4,model='Example',system='1',compiler='test'),
                    binaries={k:'a'*64 for k in ('fuya','graph','surface')},
                    samples=[self.sample(os,arch,ms) for _ in range(3)])

    def test_partial_runs_mismatched_work_and_process_failures(self):
        for index,old,new in [(0,'149455','1'),(1,'512','513'),(2,'345120','0'),
                              (1,'1,2,3,4','1,2,nan,4'),(2,'16384','8192')]:
            d=self.report()
            d['samples'][2][index]=d['samples'][2][index].replace(old,new)
            with self.assertRaises(ValueError):
                bench.fleet([d])
        d=self.report()
        d['samples'].pop()
        with self.assertRaises(ValueError):
            bench.fleet([d])

    def test_distinct_hosts_and_provenance(self):
        x=self.report()
        arm=self.report(arch='arm64',ms=2)
        windows=self.report(os='windows')
        result=bench.fleet([x,windows,arm],hosted=True)
        self.assertEqual(len(result['reports']),3)
        self.assertEqual([r['medians']['serial']['median_ms'] for r in result['reports']],[2,1,1])
        for inputs in ([x,x,arm],[x,arm],[x,windows,dict(arm,revision='b'*40)]):
            with self.assertRaises(ValueError):
                bench.fleet(inputs,hosted=True)
        arm['host']['arch']='x64'
        with self.assertRaises(ValueError):
            bench.fleet([arm])

    def test_rejects_mixed_sources_and_different_pool_sizes(self):
        old=self.report()
        with self.assertRaises(ValueError):
            bench.fleet([old,dict(self.report(arch='arm64'),source='b'*64)])
        changed=self.report()
        for trial in changed['samples']:
            trial[0]=trial[0].replace('auto,2,','auto,1,')
        with self.assertRaises(ValueError):
            bench.compare_fleet(bench.fleet([changed]),bench.fleet([old]))

    def test_reference_refuses_host_changes_and_recomputes_metrics(self):
        old=bench.fleet([self.report()])
        current=bench.fleet([dict(self.report(ms=2),revision='d'*40)])
        self.assertEqual(bench.compare_fleet(old,old),[])
        self.assertTrue(bench.compare_fleet(current,old))
        changed=self.report()
        changed['host']['compiler']='different'
        with self.assertRaises(ValueError):
            bench.compare_fleet(bench.fleet([changed]),old)
        old['reports'][0]['medians']['graph']['median_ms']=20
        with self.assertRaises(ValueError):
            bench.compare_fleet(current,old)


if __name__ == '__main__':
    unittest.main()
