"""Which version of this repository is running: the tag, the commit, and whether the tree is clean.

A production run must start from a tag with no local changes, so that the run can be reproduced from the repository.
A test may start from anything, but the fact that it did, and why, is recorded with the run (allowed_untagged).
Ignored files (build output, config/local) do not count as changes; untracked files and modified or moved
submodules do.
"""
import subprocess
from pathlib import Path


class ReleaseError(Exception):
    pass


def _git(root, *args, strip=True):
    p = subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True, timeout=30)
    # git submodule status starts every line with a flag character, a space when the submodule is as recorded
    return p.returncode, p.stdout.strip() if strip else p.stdout.rstrip('\n')


def describe(root):
    """{'commit', 'tag' (None when HEAD is not exactly on a tag), 'changes': [...], 'submodules': {path: commit}, 'submodule_problems': [...]}"""
    root = Path(root)
    rc, commit = _git(root, 'rev-parse', 'HEAD')
    if rc:
        return {'commit': None, 'tag': None, 'changes': [], 'submodules': {}, 'submodule_problems': [],
                'error': f'{root} is not a git checkout'}
    rc, tag = _git(root, 'describe', '--exact-match', '--tags', 'HEAD')
    _, status = _git(root, 'status', '--porcelain')
    subs, problems = {}, []
    _, listing = _git(root, 'submodule', 'status', strip=False)
    for line in listing.splitlines():
        flag, rest = line[:1], line[1:].split()
        if len(rest) >= 2:
            subs[rest[1]] = rest[0]
            if flag in '-+U':
                problems.append(f"submodule {rest[1]}: {({'-': 'not checked out', '+': 'at another commit than the repository records', 'U': 'merge conflict'})[flag]}")
    return {'commit': commit, 'tag': tag if rc == 0 else None, 'changes': status.splitlines(),
            'submodules': subs, 'submodule_problems': problems}


def problems(info):
    out = []
    if info.get('error'):
        return [info['error']]
    if not info['tag']:
        out.append('HEAD is not exactly on a tag')
    out += [f'local change: {line}' for line in info['changes']]
    out += info['submodule_problems']
    return out


def check(root, allow_untagged=False):
    """The release information, with 'problems' and 'allowed_untagged'. Raises ReleaseError for a production run."""
    info = describe(root)
    info['problems'] = problems(info)
    info['allowed_untagged'] = bool(allow_untagged and info['problems'])
    if info['problems'] and not allow_untagged:
        raise ReleaseError('not a clean tagged release (pass --allow-untagged for a test): ' + '; '.join(info['problems'][:5]))
    return info
