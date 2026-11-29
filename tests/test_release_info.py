import subprocess, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'nestdaq/lib'))
import release_info


def git(cwd, *args):
    subprocess.run(['git', '-C', str(cwd), '-c', 'user.name=t', '-c', 'user.email=t@example.com', *args], check=True, capture_output=True)


class ReleaseInfoTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.root = Path(self.tmp.name)
        git(self.root, 'init', '-q'); (self.root / 'a.txt').write_text('a\n')
        (self.root / '.gitignore').write_text('/config/local/\nbuild/\n')
        git(self.root, 'add', '.'); git(self.root, 'commit', '-qm', 'one')

    def tearDown(self):
        self.tmp.cleanup()

    def test_untagged_is_refused_and_allowed_with_a_record(self):
        with self.assertRaises(release_info.ReleaseError):
            release_info.check(self.root)
        info = release_info.check(self.root, allow_untagged=True)
        self.assertTrue(info['allowed_untagged']); self.assertIn('HEAD is not exactly on a tag', info['problems'])

    def test_clean_tag_passes_for_annotated_and_lightweight_tags(self):
        git(self.root, 'tag', '-a', 'v1', '-m', 'release')
        info = release_info.check(self.root)
        self.assertEqual(info['tag'], 'v1'); self.assertFalse(info['allowed_untagged']); self.assertEqual(info['problems'], [])
        git(self.root, 'tag', '-d', 'v1'); git(self.root, 'tag', 'v2')
        self.assertEqual(release_info.check(self.root)['tag'], 'v2')

    def test_changes_count_but_ignored_files_do_not(self):
        git(self.root, 'tag', 'v1')
        (self.root / 'build').mkdir(); (self.root / 'build/x').write_text('x')
        (self.root / 'config/local').mkdir(parents=True); (self.root / 'config/local/s.yaml').write_text('s')
        self.assertEqual(release_info.check(self.root)['problems'], [])
        (self.root / 'a.txt').write_text('changed\n')
        with self.assertRaises(release_info.ReleaseError) as cm:
            release_info.check(self.root)
        self.assertIn('a.txt', str(cm.exception))
        git(self.root, 'checkout', 'a.txt'); (self.root / 'new.txt').write_text('n')
        self.assertTrue(any('new.txt' in p for p in release_info.check(self.root, allow_untagged=True)['problems']))

    def test_tag_on_an_older_commit_is_not_a_release_of_head(self):
        git(self.root, 'tag', 'v1'); (self.root / 'b.txt').write_text('b\n'); git(self.root, 'add', 'b.txt'); git(self.root, 'commit', '-qm', 'two')
        self.assertIsNone(release_info.describe(self.root)['tag'])

    def test_not_a_checkout(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(release_info.ReleaseError):
                release_info.check(d)

    def test_submodule_at_another_commit_is_a_problem(self):
        sub = self.root.parent / (self.root.name + '-sub'); sub.mkdir(); git(sub, 'init', '-q'); (sub / 's').write_text('s'); git(sub, 'add', '.'); git(sub, 'commit', '-qm', 's1')
        subprocess.run(['git', '-C', str(self.root), '-c', 'protocol.file.allow=always', '-c', 'user.name=t', '-c', 'user.email=t@example.com', 'submodule', 'add', '-q', str(sub), 'sub'], check=True, capture_output=True)
        git(self.root, 'commit', '-qm', 'add sub'); git(self.root, 'tag', 'v1')
        self.assertEqual(release_info.check(self.root)['problems'], [])
        head = subprocess.run(['git', '-C', str(self.root / 'sub'), 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
        self.assertEqual(release_info.describe(self.root)['submodules'], {'sub': head})  # the whole commit, not one character short
        (sub / 's2').write_text('2'); git(sub, 'add', '.'); git(sub, 'commit', '-qm', 's2')
        git(self.root / 'sub', 'pull', '-q'); 
        problems = release_info.describe(self.root)['submodule_problems']
        self.assertTrue(problems and 'another commit' in problems[0], problems)


if __name__ == '__main__':
    unittest.main()
