#!/usr/bin/env python3
"""Reported latency equals the measured delay, per latency-blocks setting.

Drives the AU through native_nodal_au_idle_wakeups --fast-pull-blocks (a held
C4 from the start of block 40) with an isolated engine config
(PULP_NODAL_CONFIG_PATH: latencyBlocks, resamplerMode), and the CLAP
through native_nodal_clap_probe. Checks:
  * kAudioUnitProperty_Latency grows by exactly 512 samples per block
    (512 = the prepared maximum block) across 0/1/2/4/8 blocks;
  * the measured onset of the note is never earlier than the reported
    latency and at most 128 samples later (attack and oscillator phase);
  * the onsets themselves step by the same 512 x blocks within that margin;
  * no config means 1 block, the original's default;
  * the CLAP latency extension reports the same values;
  * loading a state with another resampler mode moves the reported latency
    by that mode's resampler latency (Mame HQ -> Lofi: 601 -> 515 at 1 block).
Skips (77) without PULP_NODAL_ROM.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from nodal_test_config import config_env, write_config

ONSET_MARGIN = 128  # the patch attack plus oscillator phase: 1-79 samples measured


def au(probe: str, executable: str, config: Path, extra: list[str] = ()) -> tuple[float, int, str]:
    env = config_env(os.environ, config)
    out = subprocess.run([probe, "--executable", executable, "--fast-pull-blocks", "80", "--boot-s", "4",
                          *extra], capture_output=True, text=True, env=env, timeout=300).stdout
    match = re.search(r"FAST_PULL .*silent_blocks=(\d+) .*latency_samples=([\d.]+) onset_samples=(-?\d+)", out)
    if not match or "RESULT PASS" not in out:
        raise SystemExit(f"AU render failed:\n{out}")
    if int(match.group(1)):
        raise SystemExit(f"dropped blocks:\n{out}")
    return float(match.group(2)), int(match.group(3)), out


def clap(probe: str, executable: str, config: Path) -> int:
    env = config_env(os.environ, config)
    out = subprocess.run([probe, executable, "512", "44100", "0", "0", "16",
                          "com.pulp.importer.native-nodal-rml-proof"],
                         capture_output=True, text=True, env=env, timeout=300).stdout
    match = re.search(r"CLAP_LATENCY samples=(\d+)", out)
    if not match:
        raise SystemExit(f"CLAP latency not reported:\n{out}")
    return int(match.group(1))


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    au_probe, au_exe, clap_probe, clap_exe = sys.argv[1:5]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        reported, onsets = {}, {}
        for blocks in (0, 1, 2, 4, 8):
            config = write_config(root / f"blocks{blocks}" / "NodalRed2x.xml",
                                  {"latencyBlocks": blocks, "resamplerMode": 1})
            reported[blocks], onsets[blocks], _ = au(au_probe, au_exe, config)
            clap_latency = clap(clap_probe, clap_exe, config)
            print(f"blocks={blocks} au_latency={reported[blocks]:.0f} clap_latency={clap_latency} "
                  f"onset={onsets[blocks]}")
            if clap_latency != round(reported[blocks]):
                print("FAIL the CLAP latency extension disagrees with the AU")
                return 1
            if not 0 <= onsets[blocks] - reported[blocks] <= ONSET_MARGIN:
                print("FAIL the measured onset is not at the reported latency")
                return 1
        for blocks in (1, 2, 4, 8):
            if reported[blocks] - reported[0] != 512 * blocks:
                print(f"FAIL {blocks} blocks did not add {512 * blocks} samples to the report")
                return 1
            if abs((onsets[blocks] - onsets[0]) - 512 * blocks) > ONSET_MARGIN:
                print(f"FAIL {blocks} blocks did not delay the audio by {512 * blocks} samples")
                return 1
        default, _, _ = au(au_probe, au_exe, root / "absent" / "NodalRed2x.xml")
        if default != reported[1]:
            print("FAIL no config is not 1 latency block")
            return 1
        # A state carrying another resampler mode moves the report.
        lofi_cfg = write_config(root / "lofi" / "NodalRed2x.xml", {"latencyBlocks": 1, "resamplerMode": 2})
        state = root / "lofi.state"
        lofi_latency, _, _ = au(au_probe, au_exe, lofi_cfg, ["--save-state", str(state)])
        moved, _, out = au(au_probe, au_exe, root / "blocks1" / "NodalRed2x.xml", ["--load-state", str(state)])
        before = float(re.search(r"LATENCY before_load_samples=([\d.]+)", out).group(1))
        print(f"state load: before={before:.0f} after={moved:.0f} lofi={lofi_latency:.0f}")
        if before != reported[1] or moved != lofi_latency or moved == before:
            print("FAIL the reported latency did not follow the state's resampler mode")
            return 1
    print("NODAL_LATENCY_BLOCKS_PASS report-steps onset-matches clap-agrees default-1 follows-mode")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
