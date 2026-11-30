#!/usr/bin/env python3
"""Check and write the parameter files of the HUL matrix trigger board (MTX3D-E03E42) with the pinned hul-mtx3d programs.

  check   register|nimo|matrix2d|matrix3d FILE     validate a parameter file (no board access)
  version  --ip IP --out DIR                       read the firmware ID and version (read only)
  write   register|nimo|matrix2d|matrix3d FILE --ip IP --out DIR [--index 1|2] [--yes]

The programs come from hul/mtx/build-tools.sh (hul/mtx/software by default, --software for another build). The
board address is given with --ip or HUL_MTX_IP; it is never compiled in or stored in this repository.

The upstream programs do not validate their files: a missing or unknown key writes default or garbage values to the
board, a matrix file with too many lines overruns a buffer, and a short 3D word is read past its end. `write` always
runs `check` first and refuses a file with errors. The matrix patterns and the delay/width registers are write-only
through these programs: there is no read-back, so a successful write means that no program error was seen,
not that the board holds the pattern. Verify the function on the board afterwards (see docs of the load plan).

write asks for confirmation unless --yes is given, and runs the program in a new evidence directory DIR (it must not
exist): the file is copied there with its SHA-256, and report.json records the command, the output, the build and the
result. Nothing is retried. A failed write may leave the board partially configured. With --state-dir DIR it also
leaves DIR/last-<kind>.json.
"""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
NUM_TOF, NUM_SCH, NUM_BH2 = 28, 64, 8
PROGRAMS = {'register': 'load_register', 'nimo': 'load_nimo', 'matrix2d': 'load_matrix2d', 'matrix3d': 'load_matrix3d'}
DWG_MODULES = {'MTX2D1': ('Tof', 'TofExt', 'Sch', 'Trig'), 'MTX2D2': ('Tof', 'TofExt', 'Sch', 'Trig'),
               'MTX3D': ('Tof', 'TofExt', 'Sch', 'Bh2', 'Trig')}
ERRORS = ('#E', 'No such', 'Something is wrong', 'Timeout', 'timeout')


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def data_lines(path):
    """(line number, text) of the lines the upstream programs read: not empty, not starting with '#'."""
    out = []
    with open(path, encoding='utf-8') as f:
        for n, text in enumerate(f, 1):
            text = text.rstrip('\r\n')
            if text and not text.startswith('#'):
                out.append((n, text))
    return out


def check_register(path):
    errors, seen = [], {}
    expected = {f'{m}::{d}::{r}' for m, ds in DWG_MODULES.items() for d in ds for r in ('Delay', 'Width')}
    for n, text in data_lines(path):
        t = text.split()
        if len(t) != 2 or not re.fullmatch(r'\d+', t[1]):
            errors.append(f'line {n}: "key value" with a decimal value expected')
            continue
        key, v = t[0], int(t[1])
        if key not in expected:
            errors.append(f'line {n}: unknown key {key} (the program would write a garbage address)')
            continue
        if key in seen:
            errors.append(f'line {n}: {key} appears twice')
        seen[key] = v
        if key.endswith('Delay') and not 0 <= v <= 31:
            errors.append(f'line {n}: delay {v} is outside 0-31')
        if key.endswith('Width') and not 1 <= v <= 32:
            errors.append(f'line {n}: width {v} is outside 1-32')
    for key in sorted(expected - set(seen)):
        errors.append(f'{key} is missing (the program writes every register, with defaults for the missing ones)')
    return errors, {'registers': len(seen)}


def check_nimo(path):
    errors, seen = [], {}
    for n, text in data_lines(path):
        t = text.split()
        if len(t) != 2 or t[0] not in ('OUT1', 'OUT2', 'OUT3', 'OUT4') or not re.fullmatch(r'[0-7]', t[1]):
            errors.append(f'line {n}: "OUT1..OUT4 0-7" expected')
            continue
        if t[0] in seen:
            errors.append(f'line {n}: {t[0]} appears twice')
        seen[t[0]] = int(t[1])
    for k in ('OUT1', 'OUT2', 'OUT3', 'OUT4'):
        if k not in seen:
            errors.append(f'{k} is missing')
    return errors, {'outputs': seen}


def check_matrix(path, word):
    """2D: 28 x 64 lines 'SCHnn b'; 3D: 'SCHnn bbbbbbbb' (BH2-0 ... BH2-7)."""
    errors, lines = [], data_lines(path)
    if len(lines) != NUM_TOF * NUM_SCH:
        errors.append(f'{len(lines)} data lines, {NUM_TOF * NUM_SCH} expected ({NUM_TOF} TOF x {NUM_SCH} SCH; '
                      'the program overruns its buffer with more)')
    ones = 0
    for i, (n, text) in enumerate(lines[:NUM_TOF * NUM_SCH]):
        t = text.split()
        sch = i % NUM_SCH
        if len(t) != 2 or t[0] != f'SCH{sch:02d}':
            errors.append(f'line {n}: SCH{sch:02d} expected, got {text!r} (the order must not change)')
            continue
        if not re.fullmatch(word, t[1]):
            errors.append(f'line {n}: bad pattern {t[1]!r}')
            continue
        ones += t[1].count('1')
    return errors, {'elements': len(lines), 'enabled': ones}


def check(kind, path):
    if kind == 'register':
        return check_register(path)
    if kind == 'nimo':
        return check_nimo(path)
    return check_matrix(path, r'[01]' if kind == 'matrix2d' else r'[01]{8}')


def load_build(software):
    base = Path(software)
    info_file = base / 'build-info.json'
    if not info_file.is_file():
        raise SystemExit(f'#E: {info_file} not found; run hul/mtx/build-tools.sh first')
    return base, json.loads(info_file.read_text())


def verified_program(base, info, name):
    program = base / 'bin' / name
    if not program.is_file() or sha256(program) != info.get('binaries', {}).get(name):
        raise SystemExit(f'#E: {program} differs from the build record; rebuild')
    return program


def valid_ip(ip):
    return bool(ip) and re.fullmatch(r'(\d{1,3}\.){3}\d{1,3}', ip) and all(int(x) <= 255 for x in ip.split('.'))


def get_ip(a):
    import os
    ip = a.ip or os.environ.get('HUL_MTX_IP')
    if not valid_ip(ip):
        raise SystemExit('#E: give the board address with --ip or HUL_MTX_IP (a dotted IPv4 address)')
    return ip


def new_out(out):
    out = Path(out)
    if out.exists():
        raise SystemExit(f'#E: {out} already exists')
    out.mkdir(parents=True)
    return out


def run_program(command, out, timeout):
    t0 = time.time()
    try:
        p = subprocess.run([str(c) for c in command], cwd=out, capture_output=True, text=True, timeout=timeout)
        rc, stdout, stderr = p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as exc:
        rc = 'TIMEOUT'
        stdout, stderr = [x.decode(errors='replace') if isinstance(x, bytes) else (x or '') for x in (exc.stdout, exc.stderr)]
    return {'command': [str(c) for c in command], 'seconds': round(time.time() - t0, 3), 'returncode': rc,
            'stdout': stdout, 'stderr': stderr}


def judge(run):
    text = run['stdout'] + run['stderr']
    problems = [l for l in text.splitlines() if any(e in l for e in ERRORS)]
    ok = run['returncode'] == 0 and not problems
    return ('OK' if ok else 'FAILED'), problems


def cmd_check(a):
    errors, summary = check(a.kind, a.file)
    for e in errors:
        print(f'#E: {e}')
    print(('#E: FAIL' if errors else '#D: PASS') + f' ({len(errors)} errors) {json.dumps(summary)} sha256 {sha256(a.file)}')
    return 1 if errors else 0


def cmd_version(a):
    base, info = load_build(a.software)
    program = verified_program(base, info, 'debug')
    ip = get_ip(a)
    out = new_out(a.out)
    run = run_program([program, ip], out, a.timeout)
    result, problems = judge(run)
    (out / 'report.json').write_text(json.dumps({'action': 'version', 'result': result, 'board_ip': ip, 'build': info, 'run': run,
                                                 'problems': problems}, indent=2) + '\n')
    print(run['stdout'].strip())
    print(f'#{"D" if result == "OK" else "E"}: {result}; {out / "report.json"}')
    return 0 if result == 'OK' else 1


def cmd_write(a):
    base, info = load_build(a.software)
    program = verified_program(base, info, PROGRAMS[a.kind])
    ip = get_ip(a)
    if a.kind == 'matrix2d' and a.index not in ('1', '2'):
        raise SystemExit('#E: --index 1 or 2 is needed for matrix2d')
    errors, summary = check(a.kind, a.file)
    if errors:
        for e in errors:
            print(f'#E: {e}')
        raise SystemExit(f'#E: {a.file} has {len(errors)} error(s); nothing was written')
    digest = sha256(a.file)
    target = f' (matrix {a.index})' if a.kind == 'matrix2d' else ''
    if not a.yes:
        print(f'Write {a.file} (sha256 {digest[:16]}...) to the HUL-Mtx at {ip} with {program.name}{target}. {json.dumps(summary)}')
        print('There is no read-back for this write; verify the function on the board afterwards.')
        if input('Type "write" to continue: ').strip() != 'write':
            raise SystemExit('#E: not confirmed; nothing was written')
    out = new_out(a.out)
    copy = out / Path(a.file).name
    shutil.copy2(a.file, copy)
    command = [program, ip, copy.name] + ([a.index] if a.kind == 'matrix2d' else [])
    run = run_program(command, out, a.timeout)
    result, problems = judge(run)
    report = {'action': f'write {a.kind}', 'result': result, 'board_ip': ip, 'build': info, 'summary': summary,
              'param': {'source': str(Path(a.file).resolve()), 'copy': copy.name, 'sha256': digest},
              'matrix_index': a.index if a.kind == 'matrix2d' else None, 'run': run, 'problems': problems,
              'read_back': 'none: the program writes only; a successful write is not a verification'}
    if result == 'FAILED':
        report['note'] = 'the board may be partially configured'
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    if a.state_dir:
        name = a.kind + (a.index if a.kind == 'matrix2d' else '')
        state = {'kind': a.kind, 'matrix_index': report['matrix_index'], 'result': result, 'time_iso': time.strftime('%Y-%m-%dT%H:%M:%S%z'),
                 'param_source': report['param']['source'], 'param_sha256': digest, 'report': str((out / 'report.json').resolve()),
                 'commit': info.get('commit')}
        Path(a.state_dir).mkdir(parents=True, exist_ok=True)
        tmp = Path(a.state_dir) / f'.last-{name}.json.tmp'
        tmp.write_text(json.dumps(state, indent=2) + '\n')
        tmp.replace(Path(a.state_dir) / f'last-{name}.json')
    for l in problems:
        print(f'#E: {l}')
    print(f'#{"D" if result == "OK" else "E"}: {result}; {out / "report.json"} (no read-back)')
    return 0 if result == 'OK' else 1


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--software', default=str(HERE / 'software'))
    sub = p.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('check')
    c.add_argument('kind', choices=sorted(PROGRAMS))
    c.add_argument('file')
    v = sub.add_parser('version')
    v.add_argument('--ip')
    v.add_argument('--out', required=True)
    v.add_argument('--timeout', type=float, default=30)
    w = sub.add_parser('write')
    w.add_argument('kind', choices=sorted(PROGRAMS))
    w.add_argument('file')
    w.add_argument('--ip')
    w.add_argument('--index')
    w.add_argument('--out', required=True)
    w.add_argument('--state-dir')
    w.add_argument('--yes', action='store_true')
    w.add_argument('--timeout', type=float, default=300)
    a = p.parse_args(argv)
    return {'check': cmd_check, 'version': cmd_version, 'write': cmd_write}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
