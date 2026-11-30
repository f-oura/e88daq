#!/usr/bin/env bash
# Build the HUL matrix trigger control programs (debug, load_register, load_nimo, set_nimo,
# load_matrix2d, load_matrix3d) from the hul-mtx3d submodule (hul/mtx/hul-mtx3d,
# jparc-saphire/hul-mtx3d at the pinned commit) against an installed hul-common-lib.
#
# The programs take the board address on the command line, so nothing host specific is
# compiled in. The script still copies software/ of the submodule to the output directory
# and builds there, so the submodule stays clean, and records the commits and the SHA-256
# of every program in build-info.json.
#
# Host side only: nothing here talks to a board.
#
# Usage: build-tools.sh <hul-common-lib install prefix> [out-dir]
#   the prefix is <work-dir>/hul-common-lib/install as made by amaneq/build-control-tools.sh
#   out-dir defaults to hul/mtx/software (ignored by Git)
#   result: <out-dir>/bin/*, <out-dir>/build-info.json
# Needs: make, a C++17 compiler; the submodule
#   (git submodule update --init hul/mtx/hul-mtx3d).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="${here}/hul-mtx3d"
hul="${1:?usage: $0 <hul-common-lib install prefix> [out-dir]}"
out="${2:-${here}/software}"

if [[ ! -f "${hul}/include/FPGAModule.hh" ]]; then
  echo "#E: ${hul} is not a hul-common-lib install prefix (no include/FPGAModule.hh)" >&2; exit 2
fi
hul="$(cd "${hul}" && pwd)"
if [[ ! -f "${src}/software/Makefile" ]]; then
  echo "#E: ${src} is empty; run: git submodule update --init hul/mtx/hul-mtx3d" >&2; exit 4
fi
if [[ -n "$(git -C "${src}" status --porcelain)" ]]; then
  echo "#E: ${src} has local changes; refusing to build an unpinned tree" >&2; exit 4
fi
commit="$(git -C "${src}" rev-parse HEAD)"
pinned="$(git -C "${here}" ls-tree HEAD hul-mtx3d 2>/dev/null | awk '{print $3}')"
if [[ -n "${pinned}" && "${pinned}" != "${commit}" ]]; then
  echo "#E: ${src} is at ${commit}, the repository pins ${pinned}; run: git submodule update hul/mtx/hul-mtx3d" >&2; exit 4
fi
url="$(git -C "${src}" remote get-url origin)"
# amaneq/build-control-tools.sh keeps the hul-common-lib checkout next to its install tree.
hul_commit="$(git -C "${hul}/../src" rev-parse HEAD 2>/dev/null || echo unknown)"

# Fresh copy every time; only the items made here are replaced.
mkdir -p "${out}"
out="$(cd "${out}" && pwd)"
rm -rf "${out}/Makefile" "${out}/src" "${out}/include" "${out}/bin" "${out}/build" "${out}/build-info.json"
cp -a "${src}/software/Makefile" "${src}/software/src" "${src}/software/include" "${out}/"
make -C "${out}" -j "$(nproc)" HUL_COMMON_LIB="${hul}" all

python3 - "${out}" "${commit}" "${url}" "${hul}" "${hul_commit}" <<'PY'
import hashlib, json, pathlib, sys, time
out, commit, url, hul, hul_commit = pathlib.Path(sys.argv[1]), *sys.argv[2:]
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
lib = next((p for d in ('lib64', 'lib') for p in sorted((pathlib.Path(hul) / d).glob('libHulCore.so*'))
            if p.is_file() and not p.is_symlink()), None)
info = {'source': url, 'commit': commit, 'built': time.strftime('%Y-%m-%dT%H:%M:%S%z'),
        'hul_common_lib': {'prefix': hul, 'commit': hul_commit,
                           'libHulCore_sha256': sha(lib) if lib else None},
        'binaries': {p.name: sha(p) for p in sorted((out / 'bin').iterdir()) if p.is_file()}}
(out / 'build-info.json').write_text(json.dumps(info, indent=2) + '\n')
PY

echo "#D: hul-mtx3d ${commit} (hul-common-lib ${hul_commit}) -> ${out}/bin"
sha256sum "${out}"/bin/*
