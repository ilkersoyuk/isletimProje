from pathlib import Path
import os, re, subprocess, tempfile, unittest

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / ('simulator.exe' if os.name == 'nt' else 'simulator')

class SystemTest(unittest.TestCase):
    def run_config(self, text, *options):
        self.assertTrue(EXE.is_file(), 'Derlenmiş simulator henüz yok')
        with tempfile.TemporaryDirectory() as tmp:
            cfg = Path(tmp) / 'input.cfg'
            cfg.write_text(text, encoding='ascii')
            return subprocess.run([str(EXE), *options, str(cfg)], capture_output=True, text=True, encoding='utf-8', timeout=7)

    def test_quiet_preserves_summary_and_measures_residence(self):
        cfg = '// comment\n A [ 3 ] // capacity\nP1>A\nA>C1\nA>C2\nP1:1\nC1:20\nC2:20\nt:1\n'
        p = self.run_config(cfg, '--quiet')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertNotRegex(p.stdout, r'\b(?:PUT|GET|LOCK|UNLOCK) ')
        avg = re.search(r'avg_residence_ms=([\d.]+)', p.stdout)
        self.assertIsNotNone(avg)
        self.assertGreater(float(avg[1]), 0)
        self.assertIn('invariants=OK', p.stdout)

    def test_fifo_capacity_and_totals(self):
        p = self.run_config('A[1] // yorum\nP1>A\nA>C1\nA>C2\nP1:2\nC1:20\nC2:20\nt:1\n')
        self.assertEqual(p.returncode, 0, p.stderr)
        data = re.findall(r'\b(PUT|GET) ([PC]\d+) A value=(\d+) size=(\d+)', p.stdout)
        fifo = []
        for event, _, value, size in data:
            if event == 'PUT': fifo.append(value)
            else: self.assertEqual(value, fifo.pop(0))
            self.assertEqual(int(size), len(fifo))
            self.assertLessEqual(len(fifo), 1)
        self.assertGreater(sum(event == 'GET' for event, *_ in data), 10)
        self.assertIn('wait_full', p.stdout)
        self.assertIn('deadlocks=0', p.stdout)
        self.assertIn('invariants=OK', p.stdout)

    def test_chain_pipeline(self):
        cfg = 'A[5]\nB[5]\nP1>B\nB>C3>A\nA>C1\nP1:10\nC1:5\nC3:5\nt:1\n'
        p = self.run_config(cfg)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertRegex(p.stdout, r'PUT C3 A value=\d+')
        self.assertIn('deadlocks=0', p.stdout)
        self.assertIn('invariants=OK', p.stdout)

    def test_acyclic_converter_releases_input_before_processing(self):
        p = self.run_config('A[5]\nB[5]\nP1>B\nB>C3>A\nA>C1\nP1:10\nC1:5\nC3:20\nt:1\n')
        self.assertEqual(p.returncode, 0, p.stderr)
        events = re.findall(r'\] (LOCK|UNLOCK|GET|PUT) C3 ([AB])', p.stdout)
        for i, event in enumerate(events[:-1]):
            if event == ('GET', 'B'):
                self.assertEqual(events[i + 1], ('UNLOCK', 'B'))
        self.assertIn('invariants=OK', p.stdout)

    def test_partial_logical_deadlock_is_reported(self):
        cfg = 'A[1]\nB[5]\nP1>A\nP2>B\nB>C1\nP1:2\nP2:10\nC1:5\nt:3\n'
        p = self.run_config(cfg, '--quiet')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertRegex(p.stdout, r'LOGICAL_DEADLOCK stuck=1/3')
        self.assertRegex(p.stdout, r'STUCK P1\s')
        self.assertIn('logical_deadlocks=1', p.stdout)

    def test_real_cycle_recovers_without_losing_items(self):
        p = self.run_config(self.cycle_config)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertRegex(p.stdout, r'DEADLOCK C[12] -> C[12] -> C[12]')
        self.assertIn('RECOVERY', p.stdout)
        self.assertRegex(p.stdout, r' deadlocks=[2-9]\d*| deadlocks=1\d+')
        self.assertIn('wait_lock', p.stdout)
        self.assertIn('invariants=OK', p.stdout)

    def test_no_recovery_exits_on_real_cycle(self):
        p = self.run_config(self.cycle_config, '--quiet', '--no-recovery')
        self.assertEqual(p.returncode, 6, p.stderr)
        self.assertIn('DEADLOCK', p.stdout)
        self.assertRegex(p.stdout, r'WAITFOR C\d holds=[AB] wants=[AB] owner=C\d')
        self.assertRegex(p.stdout, r'BLOCKED .*\(kilit [AB]\)')
        self.assertRegex(p.stdout, r'CONTENTION [AB]=\d')
        self.assertNotIn('RECOVERY', p.stdout)
        self.assertLess(float(re.search(r'duration_s=([\d.]+)', p.stdout)[1]), 1.5)
        self.assertIn('invariants=OK', p.stdout)

    def test_all_empty_or_full_is_reported(self):
        cfg = 'A[1]\nB[1]\nP1>A\nP2>A\nB>C1\nP1:2\nP2:2\nC1:2\nt:3\n'
        p = self.run_config(cfg, '--quiet')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn('LOGICAL_DEADLOCK', p.stdout)
        self.assertIn('logical_deadlocks=1', p.stdout)
        self.assertIn('invariants=OK', p.stdout)

    cycle_config = ('A[5]\nB[5]\nP1>A\nP2>B\nA>C1>B\nB>C2>A\n'
                    'P1:2\nP2:2\nC1:12\nC2:12\nt:2\n')

    def test_rejects_unresolved_duplicate_and_invalid_setup(self):
        cfg = 'A[2]\nP1>A\nA>C1\nA>C2\nP1:10\nC1:10\nC2:10\nt:1\n'
        for bad in [cfg.replace('A[2]', 'A[0]'), cfg+'A[3]\n', cfg.replace('C2:10','C2:0'), cfg.replace('A>C2','B>C2'), cfg.replace('C2:10\n',''), cfg.replace('A>C2\n','').replace('C2:10\n',''), cfg+'deadlock:C1,C2\n']:
            with self.subTest(config=bad):
                p = self.run_config(bad)
                self.assertNotEqual(p.returncode, 0)
                self.assertIn('CONFIG', p.stderr)

if __name__ == '__main__':
    unittest.main(verbosity=2)
