#!/usr/bin/env bash
# Copy an installed NestDAQ prefix to another directory (for example from a shared disk to the local disk
# of the DAQ host) and check that the copy runs on its own.
#
# The installed programs carry search paths that end with the absolute path of the source prefix, and they differ:
#   - most have "$ORIGIN/../lib64:<source>/lib:<source>/lib64", some as DT_RPATH (LD_LIBRARY_PATH cannot override it,
#     for example daq-webctl) and some as DT_RUNPATH. The Boost libraries are in lib/, which "$ORIGIN/../lib64" does
#     not cover, so a plain copy would load them from the source prefix. This script adds a symlink in lib64/ for each
#     library of lib/ that lib64/ does not have, so that "$ORIGIN/../lib64" finds everything inside the copy.
#   - some (FileSink, libredis++) have only absolute DT_RUNPATH entries. They need LD_LIBRARY_PATH=<prefix>/lib64:<prefix>/lib,
#     which run-timeframe-chain.py sets for every process it starts. Start the copy through the launchers with --prefix.
# No binary is modified. The script then checks the programs in bin/ and the libraries in lib64/ with that
# LD_LIBRARY_PATH and reports any library that is not found or resolves into the source prefix.
# The added links are listed in the manifest. (Libraries in lib/ are not checked one by one: loaded alone they lack
# their neighbours, which is not how they are used.)
# Text files that contain the source path (the Redis configuration, pkg-config files, example scripts)
# are rewritten to the new path and listed in the manifest too.
#
# Usage: copy-prefix.sh <source-prefix> <new-prefix>
#   <new-prefix> must not exist. Writes <new-prefix>/COPY-MANIFEST.json and <new-prefix>/SHA256SUMS
#   (every file except those two, relative paths, taken after the rewrite).
# Reads the source, writes only below <new-prefix>. Nothing is started and no board is touched.
set -euo pipefail

src="${1:?usage: $0 <source-prefix> <new-prefix>}"
dst="${2:?usage: $0 <source-prefix> <new-prefix>}"
src="$(cd "${src}" && pwd -P)"
[[ -x "${src}/bin/TimeFrameBuilder" ]] || { echo "#E: ${src} does not look like a NestDAQ prefix" >&2; exit 2; }
[[ ! -e "${dst}" ]] || { echo "#E: ${dst} already exists" >&2; exit 2; }
mkdir -p "$(dirname "${dst}")"
dst="$(cd "$(dirname "${dst}")" && pwd -P)/$(basename "${dst}")"
[[ "${dst}" != "${src}"/* && "${src}" != "${dst}"/* ]] || { echo "#E: the two prefixes are nested" >&2; exit 2; }

echo "#I: copying ${src} -> ${dst}"
cp -a "${src}" "${dst}"

# 1. Rewrite the source path in text files.
rewritten="$(mktemp)"
grep -rIl --exclude-dir=.git -F "${src}" "${dst}" > "${rewritten}" || true
while IFS= read -r f; do
  sed -i "s#${src}#${dst}#g" "${f}"
done < "${rewritten}"
echo "#I: rewrote the path in $(wc -l < "${rewritten}") text file(s)"

# 2. Make lib/ visible through "$ORIGIN/../lib64".
links="$(mktemp)"
if [[ -d "${dst}/lib" && -d "${dst}/lib64" ]]; then
  for l in "${dst}"/lib/*.so*; do
    name="$(basename "${l}")"
    if [[ ! -e "${dst}/lib64/${name}" && ! -L "${dst}/lib64/${name}" ]]; then
      ln -s "../lib/${name}" "${dst}/lib64/${name}"
      echo "lib64/${name}" >> "${links}"
    fi
  done
fi
echo "#I: added $(wc -l < "${links}") symlink(s) in lib64"

# 3. Every ELF file of the copy must load all of its libraries, none of them from the source prefix.
bad="$(mktemp)"; elf_count=0
while IFS= read -r f; do
  file -b "${f}" 2>/dev/null | grep -q '^ELF' || continue
  elf_count=$((elf_count + 1))
  out="$(env LD_LIBRARY_PATH="${dst}/lib64:${dst}/lib" ldd "${f}" 2>&1 || true)"
  grep -F "${src}" <<<"${out}" | sed "s#^#${f#${dst}/}: from source: #" >> "${bad}" || true
  grep 'not found' <<<"${out}" | sed "s#^#${f#${dst}/}: #" >> "${bad}" || true
done < <(find "${dst}/bin" "${dst}/lib64" -maxdepth 1 \( -type f -o -type l \) \( -perm -u+x -o -name '*.so*' \) -print)
echo "#I: checked ${elf_count} ELF file(s)"

# 4. Hashes and manifest.
( cd "${dst}" && find . -type f ! -name SHA256SUMS ! -name COPY-MANIFEST.json -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS )
python3 - "${src}" "${dst}" "${rewritten}" "${bad}" "${elf_count}" "${links}" <<'PY'
import json, pathlib, sys, time
src, dst, rewritten, bad, elf, links = sys.argv[1:7]
lines = lambda p: [x for x in pathlib.Path(p).read_text().splitlines() if x]
manifest = {'source': src, 'copy': dst, 'copied': time.strftime('%Y-%m-%dT%H:%M:%S%z'),
            'rewritten_text_files': sorted(x[len(dst) + 1:] for x in lines(rewritten)),
            'added_symlinks': sorted(lines(links)),
            'elf_files_checked': int(elf),
            'library_problems': sorted(lines(bad)),
            'sha256sums': 'SHA256SUMS'}
pathlib.Path(dst, 'COPY-MANIFEST.json').write_text(json.dumps(manifest, indent=2) + '\n')
PY
rm -f "${rewritten}" "${links}"
n_bad="$(wc -l < "${bad}")"
if [[ "${n_bad}" -ne 0 ]]; then
  echo "#W: ${n_bad} library problem(s); listed in ${dst}/COPY-MANIFEST.json (an unused example binary may need ROOT):"
  sed 's/^/    /' "${bad}"
fi
rm -f "${bad}"
echo "#D: copy done: ${dst} ($(du -sh "${dst}" | cut -f1), $(wc -l < "${dst}/SHA256SUMS") files)"
