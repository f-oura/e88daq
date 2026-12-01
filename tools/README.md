# tools

Offline checks of captured data. None of them contacts a board.

- `decode_amq_strtdc.py` — counts AMANEQ StrTdc words (data, heartbeat delimiters, trailers, throttling) per channel
  in a raw SiTCP capture or a FileSink file.
- `compare_hbframes.py` — compares the heartbeat-frame numbers of two captures (missing, duplicated, offset).
- `demux_timeframe.py` — checks a TimeFrameBuilder output (each TF has every FEM of the setup once, matching IDs, no duplicates,
  FileSink trailer) and writes the unchanged STF stream of each source to `<role>.stf`.
- `replay_timeframe_inputs.py` — extracts STF messages from saved per-board files as replay input for `nestdaq/scripts/run-timeframe-chain.py --replay`.
- `verify_timeframe_replay.py` — checks a replay output against those inputs byte by byte.

## Releases

- `prerelease.sh vX.Y.Z` — checks before a tag is made: the tag name is free, the tree is clean and pushed, the submodules are at the recorded
  commits, shell scripts parse, the Python tests pass. Nothing is changed.
- `e88-release status|deploy <tag>|rollback` — on the DAQ host, puts a tagged release in place (clone, build, check, read-only, switch
  `current`, restart the session page) and goes back to the previous one. It refuses to run while a DAQ session or any DAQ process is running, removes a
  half-built release on failure, and logs every call. Install it as `/opt/e88daq/bin/e88-release`. The session page service (run by the DAQ user, `Restart=on-failure`) is restarted by killing its
  main process, so no root and no sudoers entry are needed; `restart-session` does only the restart. `sync` copies the records kept on the DAQ host (`state/`, `config/`) to a shared directory, one way,
  without deleting anything and without files above 200 MB; `deploy` and `stop-session` call it at the end. The records are written on the local disk on purpose, so that a stalled shared disk cannot stop the DAQ. See the header of the script for the environment variables.

## Data copy

- `e88-data-sync` — one-way copy of the data directories (`junkdata`, `eventdata`, ...) to a directory on another host (rsync over ssh) or a local path.
  `--rate low|normal|high|unlimited|N[K|M|G]` sets the total speed (low 10 MB/s, normal 50 MB/s, high 200 MB/s), `--jobs N` runs N rsync processes side by side that share the rate,
  `--source DIR=NAME` copies DIR to `DEST/NAME/`. `--min-age MIN` leaves out files changed in the last MIN minutes (default 15, so a file still being written is not copied), `--dry-run` lists what would be copied, and `--verify`
  compares checksums afterwards. Nothing is deleted at either end, a file that is already there with the same size and time is not sent again, an interrupted copy continues,
  and only one copy runs at a time. The destination and the directories are set on the command line or in `config/local/data-sync.env` (template: `config/data-sync.env.example`).
  Run `tools/e88-data-sync --help` for the options. The destination has to be reachable without a password.
