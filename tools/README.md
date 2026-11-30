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
