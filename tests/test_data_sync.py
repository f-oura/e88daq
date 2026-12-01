"""tools/e88-data-sync with local directories (no ssh, no network)."""
import os
import pathlib
import subprocess
import tempfile
import time
import unittest

TOOL = pathlib.Path(__file__).resolve().parents[1] / 'tools' / 'e88-data-sync'


class DataSyncTest(unittest.TestCase):
    def setUp(self):
        self.tmp = pathlib.Path(tempfile.mkdtemp())
        self.src = self.tmp / 'junkdata'
        (self.src / 'sub').mkdir(parents=True)
        old = time.time() - 7200
        for name, body in (('a.dat', b'a' * 5000), ('sub/b.dat', b'b' * 7000)):
            (self.src / name).write_bytes(body)
            os.utime(self.src / name, (old, old))
        (self.src / 'new.dat').write_bytes(b'n' * 100)       # changed just now: still being written
        self.dest = self.tmp / 'dest'
        self.config = self.tmp / 'empty.env'
        self.config.write_text('')
        self.env = dict(os.environ, E88_SYNC_LOG_DIR=str(self.tmp / 'log'), HOME=str(self.tmp))

    def run_tool(self, *args):
        return subprocess.run([str(TOOL), '--config', str(self.config), '--dest', str(self.dest), '--source', str(self.src), *args],
                              capture_output=True, text=True, env=self.env, timeout=60)

    def test_copies_old_files_only_and_not_again(self):
        p = self.run_tool('--min-age', '15', '--jobs', '2', '--rate', '10M', '--verify')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue((self.dest / 'junkdata' / 'a.dat').exists())
        self.assertEqual((self.dest / 'junkdata' / 'sub' / 'b.dat').read_bytes(), b'b' * 7000)
        self.assertFalse((self.dest / 'junkdata' / 'new.dat').exists())
        again = self.run_tool()
        self.assertIn('Number of regular files transferred: 0', again.stdout)

    def test_destination_name(self):
        p = subprocess.run([str(TOOL), '--config', str(self.config), '--dest', str(self.dest), '--source', f'{self.src}=bench'],
                           capture_output=True, text=True, env=self.env, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue((self.dest / 'bench' / 'a.dat').exists())
        self.assertFalse((self.dest / 'junkdata').exists())

    def test_only_selects_files_by_name(self):
        p = self.run_tool('--only', 'a.*')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue((self.dest / 'junkdata' / 'a.dat').exists())
        self.assertFalse((self.dest / 'junkdata' / 'sub' / 'b.dat').exists())

    def test_dry_run_copies_nothing(self):
        p = self.run_tool('--dry-run')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertFalse(self.dest.exists())

    def test_verify_finds_same_size_difference(self):
        self.run_tool()
        target = self.dest / 'junkdata' / 'a.dat'
        stat = (self.src / 'a.dat').stat()
        target.write_bytes(b'X' * 5000)
        os.utime(target, (stat.st_atime, stat.st_mtime))
        p = self.run_tool('--verify')
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn('a.dat', p.stdout)

    def test_bad_arguments(self):
        for args in (('--rate', 'fast'), ('--jobs', '0'), ('--min-age', 'x')):
            self.assertEqual(self.run_tool(*args).returncode, 2, args)
        p = subprocess.run([str(TOOL), '--config', str(self.config), '--source', str(self.src)], capture_output=True, text=True, env=self.env)
        self.assertEqual(p.returncode, 2)


if __name__ == '__main__':
    unittest.main()
