# AU editor probes

`test_au_ui_comparison_probe.mm`, `test_au_browser_probe.mm`, `page_switch_probe.mm`, `clap_gui_probe.mm` and `tools/pulp/ab/probe/ab_probe.mm`
capture the editor in-process (`probe_window_capture.h`), never through the window server, so no probe can raise a Screen Recording prompt.

Sample rate: an in-process capture reads the whole editor frame back (a PNG round trip per sample), so the comparison probe samples at about
35 Hz (measured 34 to 35 Hz, 43 to 47 ms between sample starts), not the 60 Hz of the old window-server captures. Do not compare its frame-rate
or gap numbers with the earlier 60 Hz ones; each sample's real begin and end time is in `frames.jsonl`.

First frame: the editor may not have drawn when the window is ordered in. The comparison probe retries the initial capture for up to
`PROBE_FIRST_FRAME_WAIT_S` seconds (default 5), writes `initial_capture_wait_s` to `summary.json` and prints `initial_frame ... after_s=` to stderr; an
editor that never draws still fails with `CAPTURE_ERROR` (exit 4). `PROBE_FORCE_FLAT_INITIAL=1` simulates that for the control.

Capture fix: `probe_capture::image_from_file` decodes the hook's PNG from bytes held in memory. A CGImage made from a file URL decodes
lazily from the file, which the helper deletes right after reading, so every capture of a hook-enabled editor read back blank before this.
