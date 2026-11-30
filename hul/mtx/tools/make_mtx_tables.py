#!/usr/bin/env python3
"""Generate the parameter files of the MTX3D-E03E42 board for the SC x MRPC trigger.

Input: a pairs CSV with the columns sc_hul_channel_label, mrpc_hul_channel_label and accept_narrow / accept_1bin
(one row per SC group x MRPC group). Output (written to --out, never overwritten):
  matrix2d_narrow.txt   accepted pairs with accept_narrow = 1      (for load_matrix2d ... 1)
  matrix2d_1bin.txt     accepted pairs with accept_1bin = 1        (for load_matrix2d ... 2)
  matrix2d_off.txt      2D matrix, all zero (to switch the 2D triggers off)
  matrix3d_off.txt      3D matrix, all zero (BH2 is not used)      (for load_matrix3d)
  dwg_register.txt      delay/width generator settings             (for load_register)
  nimo_register.txt     NIM output selection                       (for load_nimo)
  mtx-tables.json       parameters, input hash, and the number of accepted elements of every file

Axes of the matrix: TOF (28 elements, the MAIN-U inputs) = MRPC, SCH (64 elements, the MZN inputs) = SC.
The element index is the input channel label itself, with no offset (SC labels 0..15 and 17..22 give SCH 0..15 and 17..22;
MRPC labels 1..12 give TOF 1..12). The label-to-input numbering is not checked on a board yet.
"""
import argparse, csv, hashlib, json, os, sys

NUM_TOF, NUM_SCH = 28, 64
TOF_EXT_FIRST = 24          # MAIN-U elements 24..27 are TOF-Ext, not TOF


def matrix_text(title, accepted):
    lines = ['### Bit pattern for each TOF x SCH element', '### 0 : off, 1 : on', '# ' + title]
    for tof in range(NUM_TOF):
        lines.append('# TOF segment %d' % tof)
        for sch in range(NUM_SCH):
            lines.append('SCH%02d %d' % (sch, 1 if (tof, sch) in accepted else 0))
    return '\n'.join(lines) + '\n'


def matrix3d_text():
    lines = ['### Bit pattern of BH2 for each TOF x SCH element', '### 0 : off, 1 : on',
             '# BH2-0 <====> BH2-7', '# all zero: BH2 is not used']
    for tof in range(NUM_TOF):
        lines.append('# TOF segment %d' % tof)
        for sch in range(NUM_SCH):
            lines.append('SCH%02d 00000000' % sch)
    return '\n'.join(lines) + '\n'


def dwg_text(delay, width):
    out = ['# Delay & width generator of MTX3D-E03E42. Delay 0-31, width 1-32, LSB 2.857 ns (350 MHz).',
           '# PROVISIONAL: delay and width are not tuned to the SC and MRPC timing.']
    for mod, dets in (('MTX2D1', ('Tof', 'TofExt', 'Sch', 'Trig')), ('MTX2D2', ('Tof', 'TofExt', 'Sch', 'Trig')),
                      ('MTX3D', ('Tof', 'TofExt', 'Sch', 'Bh2', 'Trig'))):
        for what, v in (('Delay', delay), ('Width', width)):
            for d in dets:
                out.append('%s::%s::%s %d' % (mod, d, what, v))
            out.append('')
    return '\n'.join(out)


def nimo_text():
    return ('# NIM output selection. 0 Trig3D, 1 Trig2Dveto1, 2 Trig2Dveto2, 3 Trig2D1, 4 Trig2D2, 5 tofOR, 6 schOR, 7 bh2OR\n'
            '# PROVISIONAL: which result goes to the trigger board is not decided.\n'
            'OUT1  3\nOUT2  4\nOUT3  5\nOUT4  6\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pairs_csv')
    ap.add_argument('--out', required=True, help='new directory')
    ap.add_argument('--delay', type=int, default=0)
    ap.add_argument('--width', type=int, default=10)
    a = ap.parse_args()
    if not (0 <= a.delay <= 31 and 1 <= a.width <= 32):
        sys.exit('delay must be 0-31 and width 1-32')
    raw = open(a.pairs_csv, 'rb').read()
    sets = {'narrow': set(), '1bin': set()}
    sc_labels, mrpc_labels = set(), set()
    for r in csv.DictReader(raw.decode().splitlines()):
        sch = int(r['sc_hul_channel_label'])
        tof = int(r['mrpc_hul_channel_label'])
        sc_labels.add(sch); mrpc_labels.add(tof)
        if not (0 <= sch < NUM_SCH and 0 <= tof < TOF_EXT_FIRST):
            sys.exit('label out of range: SC %d, MRPC %d' % (sch, tof))
        if r['accept_narrow'] == '1': sets['narrow'].add((tof, sch))
        if r['accept_1bin'] == '1': sets['1bin'].add((tof, sch))
    if not sets['narrow'] <= sets['1bin']:
        sys.exit('narrow is not a subset of 1bin')
    os.makedirs(a.out)          # fails when it exists: no overwrite
    files = {'matrix2d_narrow.txt': matrix_text('narrow acceptance', sets['narrow']),
             'matrix2d_1bin.txt': matrix_text('acceptance with one cell of margin', sets['1bin']),
             'matrix2d_off.txt': matrix_text('all off', set()),
             'matrix3d_off.txt': matrix3d_text(),
             'dwg_register.txt': dwg_text(a.delay, a.width), 'nimo_register.txt': nimo_text()}
    info = {'input': os.path.basename(a.pairs_csv), 'input_sha256': hashlib.sha256(raw).hexdigest(),
            'index_rule': 'element = channel label (no offset); TOF = MRPC (MAIN-U), SCH = SC (MZN)',
            'delay': a.delay, 'width': a.width, 'sc_sch_indices': sorted(sc_labels), 'mrpc_tof_indices': sorted(mrpc_labels),
            'accepted': {k: len(v) for k, v in sets.items()}, 'files': {}}
    for name, text in files.items():
        with open(os.path.join(a.out, name), 'x') as f:
            f.write(text)
        info['files'][name] = hashlib.sha256(text.encode()).hexdigest()
    with open(os.path.join(a.out, 'mtx-tables.json'), 'x') as f:
        json.dump(info, f, indent=1)
    print('wrote', a.out, info['accepted'])


if __name__ == '__main__':
    main()
