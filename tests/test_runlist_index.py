import subprocess, sys, tempfile, unittest
from pathlib import Path
import yaml

SCRIPT = Path(__file__).resolve().parent.parent / 'run-control/runlist-index.py'


def entry(run, locator, size, comments='', start='2026-12-03T07:00:00+09:00', stop='2026-12-03T07:00:10+09:00'):
    return {'run': {'run_number': run, 'start_time': start, 'stop_time': stop, 'duration_s': 10.0},
            'file': {'locator': locator, 'sha256': 'ab' * 32, 'size_bytes': size},
            'quality': {'comments': comments}, 'release': {'tag': 'v1'},
            'daq': {'samplers': [{'ip': '192.0.2.30', 'role': 'hrtdc'}, {'ip': '192.0.2.18', 'role': 'receiver'}],
                    'side_filter': {'kind_at_start': 'sc', 'prescale_at_start': '100'}}}


class RunlistIndexTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = Path(self.tmp.name)
        (self.d / 'runlist').mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, name, doc):
        (self.d / 'runlist' / name).write_text(yaml.safe_dump(doc))

    def run_script(self, *extra):
        return subprocess.run([sys.executable, str(SCRIPT), str(self.d), *extra], capture_output=True, text=True, check=True).stdout

    def test_index_rows_and_clean_checks(self):
        (self.d / 'run000001.dat').write_bytes(b'x' * 100)
        self.put('run000001.yaml', entry(1, 'host:/data/run000001.dat', 100, 'first'))
        self.put('run000002.yaml', entry(2, 'none (--no-file)', 0, 'a | b'))
        out = self.run_script()
        self.assertIn('2 runs, 0 checks', out)
        md = (self.d / 'runlist/index.md').read_text()
        self.assertIn('| 1 | 2026-12-03 07:00:00 | 10.0 | 0.00 GB | sc 1/100 | .30 | v1 | first |', md)
        self.assertIn('| 2 | 2026-12-03 07:00:00 | 10.0 | none |', md)
        self.assertIn('a / b', md)  # a pipe in a comment does not break the table
        self.assertIn('None.', md)
        tsv = (self.d / 'runlist/index.tsv').read_text().splitlines()
        self.assertEqual(tsv[0].split('\t')[:2], ['run', 'start'])
        self.assertEqual(len(tsv), 3)

    def test_checks(self):
        (self.d / 'run000001.dat').write_bytes(b'x' * 100)          # the entry says no file
        self.put('run000001.yaml', entry(1, 'none (--no-file)', 0))
        self.put('run000002.yaml', entry(2, 'host:/data/run000002.dat', 50))  # the file is missing
        (self.d / 'run000003.dat').write_bytes(b'x' * 10)           # no entry
        (self.d / 'run000004.dat').write_bytes(b'x' * 10)           # another size than the entry
        self.put('run000004.yaml', entry(4, 'host:/data/run000004.dat', 20))
        self.put('run000004.first-use-no-file.yaml', entry(4, 'none', 0))  # a second record of the number
        (self.d / 'runlist' / 'run000005.yaml').write_text('run: [unclosed')
        out = self.run_script()
        for text in ('run 1: the run list says no file', 'run 2: the run list names run000002.dat but the file is not',
                     'run 3: run000003.dat has no run list entry', 'run 4: the file is 10 bytes, the run list says 20',
                     'run 4: has other records', 'run 5: the run list cannot be read'):
            self.assertIn(text, out)

    def test_readme_only_when_absent(self):
        self.put('run000001.yaml', entry(1, 'none', 0))
        self.run_script('--readme')
        readme = self.d / 'README.md'
        self.assertIn('# E88 run data', readme.read_text())
        readme.write_text('mine')
        self.assertIn('not overwritten', self.run_script('--readme'))
        self.assertEqual(readme.read_text(), 'mine')
        self.run_script('--readme', '--force')
        self.assertIn('# E88 run data', readme.read_text())

    def test_no_runlist(self):
        empty = tempfile.mkdtemp()
        r = subprocess.run([sys.executable, str(SCRIPT), empty], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)


if __name__ == '__main__':
    unittest.main()
