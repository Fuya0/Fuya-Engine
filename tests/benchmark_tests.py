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


if __name__ == '__main__':
    unittest.main()
