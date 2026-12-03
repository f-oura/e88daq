#!/usr/bin/env python3
"""Make an index of the runs of a data directory from its run list (runlist/runNNNNNN.yaml) and the files on disk.

Writes <data dir>/runlist/index.md and index.tsv (always) and <data dir>/README.md (only with --readme, and only if absent
unless --force). Reads only; nothing else is touched. The index compares the run list with the files: a run list that says
"no file" while a run file exists (a reused run number), a missing or resized file, and files without a run list entry are
listed under "Checks".

usage: runlist-index.py DATA_DIR [--readme] [--force]
"""
import argparse
import datetime
import glob
import os
import re
import sys

import yaml

README = """# E88 run data

Raw data of the E88 DAQ, one set of files per run. Written by the DAQ (run-control of e88daq); do not edit or
rename the files.

| File | Content |
|---|---|
| `runNNNNNN.dat` | time frames of the run (FileSink). Absent when the run was taken without a file (`--no-file`) |
| `runNNNNNN_sc.dat` | output of the side filter on the dqm path (the suffix is `_sc` for the SC, SC-MRPC and trigger filters, `_ps` for the plain prescale filter, `_wN` for worker N) |
| `runNNNNNN_sc.marks.tsv` | one row per kept time frame of that filter: why it was kept (reasons), SC counters, MRPC pairs, coincidences |
| `runNNNNNN_sc.summary.json` | the filter kind, its settings and the parameter files (with sha256), counts of received, kept, prescaled time frames |
| `runlist/runNNNNNN.yaml` | the record of the run: times, file and sha256, boards and their firmware, mezzanine polarity, HUL-Trigger parameters, filter, software versions, comments |
| `runlist/runNNNNNN.snapshot/` | copies of the configuration files used by the run (setup, e88param files, HUL parameters, redis, preflight) |
| `runlist/index.md`, `runlist/index.tsv` | one row per run, made from the run list and the files (see below) |

## Finding a run

`runlist/index.md` has one row per run (start, duration, data file and size, filter output, HR-TDC boards, release, comments) and,
at the end, a list of checks (for example a run list that says "no file" while a run file exists). Read the run's own yaml for
everything else. The conditions of the run that are not in the yaml (high voltage, thresholds, beam) are only in its comment; if they
matter, put them in the comment when the run is taken.

The index is made by `run-control/runlist-index.py` of e88daq (`python3 run-control/runlist-index.py <this directory>`); it is
not updated by the DAQ, so run it again after new runs. Test directories are not part of this index.

The run files can be read with the online analyzer (`nda-replay --input runNNNNNN.dat`, see e88daq/online-analyzer) while the run is
being written, and after it. Analysis results are kept elsewhere and are not linked from here.
"""


def load(path):
    try:
        with open(path) as f:
            return yaml.safe_load(f) or {}
    except Exception as e:  # unreadable record: show it instead of failing
        return {'_error': str(e)}


def dic(x):
    return x if isinstance(x, dict) else {}


def val(x):
    return None if x in (None, 'UNBOUND', '') else x


def gb(n):
    return '%.2f GB' % (n / 1e9) if n else ''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('data_dir', help='the data directory (the storage directory of the setup file)')
    ap.add_argument('--readme', action='store_true', help='also write README.md (if absent)')
    ap.add_argument('--force', action='store_true', help='overwrite README.md')
    args = ap.parse_args()
    d = args.data_dir
    rl = os.path.join(d, 'runlist')
    if not os.path.isdir(rl):
        sys.exit('no runlist directory in ' + d)

    rows, checks = [], []
    runs = set()
    for p in sorted(glob.glob(os.path.join(rl, 'run??????.yaml'))):
        n = int(re.search(r'run(\d{6})\.yaml$', p).group(1))
        runs.add(n)
        y = load(p)
        if '_error' in y:
            rows.append({'run': n, 'comments': 'UNREADABLE RECORD: ' + y['_error']})
            checks.append('run %d: the run list cannot be read (%s)' % (n, y['_error']))
            continue
        run = dic(y.get('run'))
        f = dic(y.get('file'))
        daq = dic(y.get('daq'))
        q = dic(y.get('quality'))
        sf = dic(daq.get('side_filter'))
        hul = dic(dic(y.get('trigger')).get('hul_trigger'))
        samplers = daq.get('samplers') if isinstance(daq.get('samplers'), list) else []
        tdc = sorted(re.sub(r'\D', '', str(s.get('ip', '')).split('.')[-1]) for s in samplers if isinstance(s, dict) and s.get('role') == 'hrtdc')
        base = 'run%06d' % n
        dat = os.path.join(d, base + '.dat')
        on_disk = os.path.getsize(dat) if os.path.exists(dat) else None
        locator = f.get('locator') or ''
        has_file = bool(locator) and not locator.startswith('none')
        size = f.get('size_bytes') or 0
        others = sorted(os.path.basename(x) for x in glob.glob(os.path.join(d, base + '_*.dat')))
        if has_file and on_disk is None:
            checks.append('run %d: the run list names %s but the file is not in the directory' % (n, base + '.dat'))
        elif has_file and size and on_disk != size:
            checks.append('run %d: the file is %d bytes, the run list says %d (still being written, or replaced)' % (n, on_disk, size))
        elif not has_file and on_disk is not None:
            checks.append('run %d: the run list says no file, but %s exists (%s); the run number was probably used twice, '
                          'so the record may not describe the file' % (n, base + '.dat', gb(on_disk)))
        stop = val(run.get('stop_time'))
        other = sorted(os.path.basename(x) for x in glob.glob(os.path.join(rl, base + '.*.yaml')))
        if other:
            checks.append('run %d: has other records of the same run number (%s); the number was used more than once' % (n, ', '.join(other)))
        rows.append({
            'run': n,
            'start': (val(run.get('start_time')) or '').replace('T', ' ')[:19],
            'stop': (stop or '').replace('T', ' ')[:19],
            'duration_s': run.get('duration_s') if val(run.get('duration_s')) is not None else '',
            'file': gb(on_disk if on_disk is not None else 0) if has_file or on_disk else 'none',
            'filter': ('%s 1/%s' % (sf.get('kind_at_start'), sf.get('prescale_at_start'))) if sf else '',
            'filter_files': ' '.join(others),
            'hrtdc': ' '.join('.' + t for t in tdc),
            'release': dic(y.get('release')).get('tag') or '',
            'hul_param': (dic(hul.get('register_param')).get('file') or '') + ('; ' + hul.get('param_file') if hul.get('param_file') else ''),
            'sha256': f.get('sha256') if has_file else '',
            'comments': val(q.get('comments')) or '',
            'flag': 'running or not closed' if not stop else '',
        })

    for p in sorted(glob.glob(os.path.join(d, 'run??????.dat'))):
        n = int(re.search(r'run(\d{6})\.dat$', p).group(1))
        if n not in runs:
            checks.append('run %d: %s has no run list entry' % (n, os.path.basename(p)))

    now = datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    cols = ['run', 'start', 'duration_s', 'file', 'filter', 'hrtdc', 'release', 'comments']
    heads = ['Run', 'Start', 'Duration [s]', 'Data file', 'Filter (kind, prescale)', 'HR-TDC boards', 'Release', 'Comment']
    with open(os.path.join(rl, 'index.md'), 'w') as o:
        o.write('# Runs in %s\n\nMade %s from runlist/*.yaml and the files of this directory (run-control/runlist-index.py). '
                'Not updated by the DAQ: run the script again after new runs.\n\n' % (os.path.basename(d.rstrip('/')), now))
        o.write('| ' + ' | '.join(heads) + ' |\n|' + '---|' * len(heads) + '\n')
        for r in rows:
            cells = [str(r.get(c, '')).replace('|', '/') for c in cols]
            if r.get('flag'):
                cells[-1] = (cells[-1] + ' [' + r['flag'] + ']').strip()
            o.write('| ' + ' | '.join(cells) + ' |\n')
        o.write('\n## Checks\n\n')
        o.write(''.join('- ' + c + '\n' for c in checks) if checks else 'None.\n')
    tcols = ['run', 'start', 'stop', 'duration_s', 'file', 'sha256', 'filter', 'filter_files', 'hrtdc', 'release', 'hul_param', 'comments', 'flag']
    with open(os.path.join(rl, 'index.tsv'), 'w') as o:
        o.write('\t'.join(tcols) + '\n')
        for r in rows:
            o.write('\t'.join(str(r.get(c, '')).replace('\t', ' ') for c in tcols) + '\n')
    if args.readme:
        rp = os.path.join(d, 'README.md')
        if os.path.exists(rp) and not args.force:
            print('README.md exists; not overwritten (use --force)')
        else:
            open(rp, 'w').write(README)
    print('%d runs, %d checks -> %s' % (len(rows), len(checks), os.path.join(rl, 'index.md')))
    for c in checks:
        print('  ' + c)


if __name__ == '__main__':
    main()
