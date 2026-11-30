#!/usr/bin/env bash
# Checks to run before a tag is made: tests, shell syntax, a clean and pushed tree, and a tag name that is free.
#   tools/prerelease.sh vX.Y.Z
# Nothing is changed. It does not replace trying the new release on a replay; it catches the slips that need no DAQ.
set -uo pipefail
cd "$(dirname "$0")/.."
tag=${1:-}
fail=0
check() { if "${@:2}" >/tmp/prerelease.$$ 2>&1; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     /' /tmp/prerelease.$$ | tail -8; fail=1; fi; rm -f /tmp/prerelease.$$; }

[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "usage: $0 vX.Y.Z"; exit 2; }
check "tag name is free (local and origin)" bash -c "! git rev-parse -q --verify refs/tags/$tag >/dev/null && [ -z \"\$(git ls-remote --tags origin $tag)\" ]"
check "working tree is clean" bash -c '[ -z "$(git status --porcelain --untracked-files=no)" ]'
check "HEAD is on origin/main" bash -c 'git fetch -q origin && [ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ]'
check "submodules are at the recorded commits" bash -c '! git submodule status | grep -q "^[+-U]"'
check "shell scripts parse" bash -c 'for f in $(git ls-files "*.sh") tools/e88-release tools/prerelease.sh; do bash -n "$f" || exit 1; done'
check "python tests" python3 -m unittest discover -s tests
if python3 -c 'import esprima' 2>/dev/null; then
    check "controller page script parses (esprima)" python3 - <<'PY'
import re, esprima
html = open('nestdaq/webctl/daq-webctl.html', encoding='utf-8').read()
for n, body in enumerate(re.findall(r'<script>(.*?)</script>', html, re.S)):
    esprima.parseScript(body)
PY
else
    echo "skip controller page script parse (esprima is not installed; the key syntax is tested)"
fi
[[ $fail == 0 ]] && echo "ready: git tag -a $tag -m '...' && git push origin $tag" || { echo "NOT READY"; exit 1; }
