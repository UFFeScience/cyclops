"""Run the solver on the example instances, and check the batch script.

The solver validates its own schedule and exits with an error if a constraint is violated, so an exit status of 0
means a valid schedule.

Usage: python3 test/schedules_test.py bin/wf_security_greedy.x
"""

import importlib.util
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOLVER = None
INSTANCES = sorted(p.stem for p in (ROOT / 'input/tasks_and_files').glob('*.dag'))
# The randomized heuristics take too long for a test in the largest instances
SMALL = [i for i in INSTANCES if not i.startswith('Sipht') and not i.endswith('_100')]


def solve(instance, algorithm, seed=1, extra=()):
    with tempfile.TemporaryDirectory() as log_dir:
        return subprocess.run([SOLVER,
                               f'--tasks_and_files={ROOT}/input/tasks_and_files/{instance}.dag',
                               f'--cluster={ROOT}/input/clouds/heterogeneous_16_buckets.vcl',
                               f'--conflict_graph={ROOT}/input/conflict_graph/{instance}.scg',
                               f'--algorithm={algorithm}', f'--seed={seed}', f'--log_dir={log_dir}', *extra],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True,
                              timeout=300)


class SchedulesTest(unittest.TestCase):
    def check(self, runs):
        with ThreadPoolExecutor(max(1, (os.cpu_count() or 2) // 2)) as executor:
            results = list(executor.map(lambda r: solve(*r), runs))
        for run, result in zip(runs, results):
            with self.subTest(run=run):
                self.assertEqual(result.returncode, 0, result.stderr[-500:])

    def test_heft_in_every_instance(self):
        self.check([(i, 'heft') for i in INSTANCES])

    def test_grch(self):
        self.check([(i, 'grch', seed) for i in SMALL for seed in (1, 2)])

    def test_grasp(self):
        self.check([(i, 'grasp', seed) for i in SMALL for seed in (1, 2)])

    def test_same_seed_same_result(self):
        # The first four fields are the objective value, makespan, cost, and exposure; others are execution times
        a, b = (solve('Inspiral_030', 'grasp', 7).stdout.splitlines()[-1].split()[:4] for _ in range(2))
        self.assertEqual(a, b)

    def test_number_of_iteration_is_a_limit(self):
        result = solve('Inspiral_030', 'grch', extra=('--number_of_iteration=3',))
        self.assertEqual(result.stdout.splitlines()[-1].split()[5], '3')


@unittest.skipIf(sys.version_info < (3, 8), 'run-batch.py needs Python 3.8')
class BatchTest(unittest.TestCase):
    def test_parse_result(self):
        spec = importlib.util.spec_from_file_location('run_batch', str(ROOT / 'script/run-batch.py'))
        run_batch = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(run_batch)

        fields = '0.5 100.0 0.2 0.3 1.5 20 10 0.8 0.11 12 0.13 14 0.15 16'
        self.assertEqual(run_batch.parse_result(fields).groups(), tuple(fields.split()))
        self.assertEqual(run_batch.parse_result('0.5 100.0 0.2 0.3 1.5 20 10 0.8').group(8), '0.8')
        self.assertIsNone(run_batch.parse_result('Number of files: 49'))

    def test_local_search_columns(self):
        """Each local search column of the CSV has to come from its own field."""
        with tempfile.TemporaryDirectory() as directory:
            work = pathlib.Path(directory)
            (work / 'bin').mkdir()
            (work / 'temp/clouds').mkdir(parents=True)
            (work / 'temp/clouds/4_1_4_16_2_4_heterogeneous_cloud.vcl').touch()
            (work / 'instances.txt').write_text('Example\n')
            (work / 'algorithms.txt').write_text('grasp\n')
            fake = work / 'bin/wf_security_greedy.x'
            fake.write_text('#!/bin/sh\necho 0.5 100.0 0.2 0.3 1.5 20 10 0.8 0.11 12 0.13 14 0.15 16\n')
            fake.chmod(0o755)
            subprocess.run([sys.executable, str(ROOT / 'script/run-batch.py'), '--instances-file=instances.txt',
                            '--algorithms-file=algorithms.txt', '--output-path=.', '--log-dir=log',
                            '--temp-dir=temp/run'],
                           cwd=directory, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=60)
            rows = (work / 'wf_security_executions.csv').read_text().splitlines()
            self.assertEqual(len(rows), 4)  # Header and three combinations of weights
            row = dict(zip(rows[0].split(','), rows[1].split(',')))
            self.assertEqual([float(row[f'lsn_{kind}_{i}']) for i in (1, 2, 3) for kind in ('time', 'noi')],
                             [0.11, 12, 0.13, 14, 0.15, 16])


if __name__ == '__main__':
    SOLVER = str(pathlib.Path(sys.argv.pop(1)).resolve())
    unittest.main(verbosity=2)
