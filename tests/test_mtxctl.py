"""Tests of hul/mtx/mtxctl.py. The board programs are replaced by fake scripts: nothing here talks to a board."""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import stat
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('mtxctl', ROOT / 'hul/mtx/mtxctl.py')
mtxctl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mtxctl)
PARAM = ROOT / 'hul/mtx/param/v2'


def run(args):
    out = io.StringIO()
    try:
        with contextlib.redirect_stdout(out):
            rc = mtxctl.main(args)
    except SystemExit as exc:
        rc = exc.code if isinstance(exc.code, int) else 1
        out.write(str(exc.code))
    return rc, out.getvalue()


def matrix(n_lines=1792, word='0', swap=None):
    lines = ['# test']
    for i in range(n_lines):
        lines.append(f'SCH{(i % 64):02d} {word}')
    if swap:
        lines[1], lines[2] = lines[2], lines[1]
    return '\n'.join(lines) + '\n'


class Check(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, name, text):
        p = self.dir / name
        p.write_text(text)
        return str(p)

    def test_generated_files_pass(self):
        for kind, name in (('register', 'dwg_register.txt'), ('nimo', 'nimo_register.txt'), ('matrix2d', 'matrix2d_narrow.txt'),
                           ('matrix2d', 'matrix2d_1bin.txt'), ('matrix3d', 'matrix3d_off.txt')):
            if not (PARAM / name).exists():
                self.skipTest('param/v2 not present')
            rc, text = run(['check', kind, str(PARAM / name)])
            self.assertEqual(rc, 0, text)

    def test_matrix_errors(self):
        self.assertEqual(run(['check', 'matrix2d', self.put('a', matrix(1793))])[0], 1)   # buffer overrun
        self.assertEqual(run(['check', 'matrix2d', self.put('b', matrix(1791))])[0], 1)
        self.assertEqual(run(['check', 'matrix2d', self.put('c', matrix(swap=True))])[0], 1)   # order
        self.assertEqual(run(['check', 'matrix2d', self.put('d', matrix(word='2'))])[0], 1)
        self.assertEqual(run(['check', 'matrix3d', self.put('e', matrix(word='0000000'))])[0], 1)   # short 3D word
        self.assertEqual(run(['check', 'matrix3d', self.put('f', matrix(word='00000000'))])[0], 0)

    def test_register_and_nimo_errors(self):
        good = (PARAM / 'dwg_register.txt')
        if not good.exists():
            self.skipTest('param/v2 not present')
        text = good.read_text()
        self.assertEqual(run(['check', 'register', self.put('r1', text + 'MTX2D9::Tof::Delay 0\n')])[0], 1)   # unknown key
        self.assertEqual(run(['check', 'register', self.put('r2', text.replace('MTX3D::Trig::Width 10\n', ''))])[0], 1)   # missing
        self.assertEqual(run(['check', 'register', self.put('r3', text.replace('MTX3D::Trig::Width 10', 'MTX3D::Trig::Width 33'))])[0], 1)
        self.assertEqual(run(['check', 'register', self.put('r4', text.replace('MTX3D::Trig::Width 10', 'MTX3D::Trig::Width 0'))])[0], 1)
        self.assertEqual(run(['check', 'nimo', self.put('n1', 'OUT1 3\nOUT2 4\nOUT3 5\n')])[0], 1)
        self.assertEqual(run(['check', 'nimo', self.put('n2', 'OUT1 3\nOUT2 4\nOUT3 5\nOUT5 1\n')])[0], 1)   # unknown key (address 0)
        self.assertEqual(run(['check', 'nimo', self.put('n3', 'OUT1 8\nOUT2 4\nOUT3 5\nOUT4 1\n')])[0], 1)


class Write(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        sw = self.dir / 'sw'
        (sw / 'bin').mkdir(parents=True)
        self.software = str(sw)
        info = {'commit': 'fake', 'binaries': {}}
        for name in mtxctl.PROGRAMS.values():
            p = sw / 'bin' / name
            p.write_text('#!/bin/sh\necho "args: $@"\nexit ${FAKE_RC:-0}\n')
            p.chmod(p.stat().st_mode | stat.S_IXUSR)
            info['binaries'][name] = hashlib.sha256(p.read_bytes()).hexdigest()
        (sw / 'build-info.json').write_text(json.dumps(info))
        self.nimo = self.dir / 'nimo.txt'
        self.nimo.write_text('OUT1 3\nOUT2 4\nOUT3 5\nOUT4 6\n')

    def tearDown(self):
        self.tmp.cleanup()

    def test_write_records_a_report(self):
        out = self.dir / 'o1'
        rc, text = run(['--software', self.software, 'write', 'nimo', str(self.nimo), '--ip', '192.0.2.1', '--out', str(out), '--yes',
                        '--state-dir', str(self.dir / 'state')])
        self.assertEqual(rc, 0, text)
        rep = json.loads((out / 'report.json').read_text())
        self.assertEqual(rep['result'], 'OK')
        self.assertEqual(rep['param']['sha256'], hashlib.sha256(self.nimo.read_bytes()).hexdigest())
        self.assertIn('192.0.2.1 nimo.txt', rep['run']['stdout'])
        self.assertTrue((self.dir / 'state/last-nimo.json').exists())
        self.assertEqual(run(['--software', self.software, 'write', 'nimo', str(self.nimo), '--ip', '192.0.2.1', '--out', str(out), '--yes'])[0], 1)   # out exists

    def test_matrix2d_needs_an_index_and_passes_it(self):
        m = self.dir / 'm.txt'
        m.write_text(matrix())
        self.assertNotEqual(run(['--software', self.software, 'write', 'matrix2d', str(m), '--ip', '192.0.2.1', '--out', str(self.dir / 'o2'), '--yes'])[0], 0)
        out = self.dir / 'o3'
        rc, text = run(['--software', self.software, 'write', 'matrix2d', str(m), '--ip', '192.0.2.1', '--index', '2', '--out', str(out), '--yes'])
        self.assertEqual(rc, 0, text)
        self.assertIn('192.0.2.1 m.txt 2', json.loads((out / 'report.json').read_text())['run']['stdout'])

    def test_failure_and_refusals(self):
        out = self.dir / 'o4'
        os.environ['FAKE_RC'] = '3'
        try:
            rc, _ = run(['--software', self.software, 'write', 'nimo', str(self.nimo), '--ip', '192.0.2.1', '--out', str(out), '--yes'])
        finally:
            del os.environ['FAKE_RC']
        self.assertEqual(rc, 1)
        self.assertEqual(json.loads((out / 'report.json').read_text())['result'], 'FAILED')
        bad = self.dir / 'bad.txt'
        bad.write_text('OUT1 3\n')
        out5 = self.dir / 'o5'
        self.assertNotEqual(run(['--software', self.software, 'write', 'nimo', str(bad), '--ip', '192.0.2.1', '--out', str(out5), '--yes'])[0], 0)
        self.assertFalse(out5.exists())   # nothing was run
        self.assertNotEqual(run(['--software', self.software, 'write', 'nimo', str(self.nimo), '--ip', 'not-an-ip', '--out', str(self.dir / 'o6'), '--yes'])[0], 0)
        prog = Path(self.software) / 'bin/load_nimo'
        prog.write_text('#!/bin/sh\necho changed\n')
        self.assertNotEqual(run(['--software', self.software, 'write', 'nimo', str(self.nimo), '--ip', '192.0.2.1', '--out', str(self.dir / 'o7'), '--yes'])[0], 0)


if __name__ == '__main__':
    unittest.main()
