#!/usr/bin/env python3
"""The AU renders through the resampler mode it is told to use.

Drives native_nodal_au_idle_wakeups --fast-pull-blocks (a held C4) with an
isolated shared config file (PULP_NODAL_CONFIG_PATH, key resamplerMode) and checks:
  * with no config the instance uses Mame HQ (the original's default);
  * Mame Lofi has clearly less top-band content than Mame HQ, Legacy differs
    from Lofi, so the configured mode reaches the audio;
  * a state saved in Lofi and loaded into an instance whose config says
    Legacy renders as Lofi (the state's RSMP wins), and loading it does not
    rewrite the config default.
The emulator is not sample-deterministic across launches: one mode lands in
one of two renders about 0.6-1 dB apart in this measure (the original shows
the same spread). Mame Lofi sits ~4 dB below both other modes, so every check
is a separation from Lofi with margin, never an exact match; Legacy and Mame
HQ are told apart only by the config and state unit tests.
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


def render(probe: str, executable: str, config: Path, extra: list[str] = ()) -> float:
    env = config_env(os.environ, config)
    out = subprocess.run([probe, "--executable", executable, "--fast-pull-blocks", "300",
                          "--boot-s", "4", *extra],
                         capture_output=True, text=True, env=env, timeout=300).stdout
    match = re.search(r"FAST_PULL .*silent_blocks=(\d+) .*hf4_db=(-?[\d.]+)", out)
    if not match or "RESULT PASS" not in out:
        raise SystemExit(f"render failed ({config.read_text() if config.exists() else 'no config'}):\n{out}")
    if int(match.group(1)) != 0:
        raise SystemExit(f"dropped blocks in render:\n{out}")
    return float(match.group(2))


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    probe, executable = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        absent = root / "absent" / "NodalRed2x.xml"
        default = render(probe, executable, absent)
        modes = {}
        for mode in (0, 1, 2):
            config = write_config(root / f"mode{mode}" / "NodalRed2x.xml", {"resamplerMode": mode})
            modes[mode] = render(probe, executable, config)
        print(f"hf4_db default={default:.3f} legacy={modes[0]:.3f} hq={modes[1]:.3f} lofi={modes[2]:.3f}")
        if abs(default - modes[1]) > 1.2 or default < modes[2] + 2.0:
            print("FAIL no config does not render as Mame HQ")
            return 1
        if modes[2] > modes[1] - 2.5:
            print("FAIL Mame Lofi is not darker than Mame HQ")
            return 1
        if modes[0] < modes[2] + 2.0:
            print("FAIL Legacy renders like Mame Lofi")
            return 1

        # An earlier port build's own engine file next to the shared one is
        # migrated at startup: its mode is used and lands in the shared file,
        # and the old file is renamed .migrated.
        migrate_cfg = write_config(root / "migrate" / "NodalRed2x.xml", {"skinFile": "n2xTrancy.rml"})
        legacy = migrate_cfg.parent / "NodalRed2x-pulp-engine.cfg"
        legacy.write_text("resamplerMode=2\n", encoding="utf-8")
        migrated = render(probe, executable, migrate_cfg)
        shared = migrate_cfg.read_text(encoding="utf-8")
        print(f"hf4_db migrated_legacy_lofi={migrated:.3f}")
        if (legacy.exists() or not legacy.with_name(legacy.name + ".migrated").exists()
                or '<VALUE name="resamplerMode" val="2"/>' not in shared
                or '<VALUE name="skinFile" val="n2xTrancy.rml"/>' not in shared):
            print(f"FAIL the legacy engine file was not migrated into the shared file:\n{shared}")
            return 1
        if migrated > modes[1] - 2.0 or abs(migrated - modes[2]) > abs(migrated - modes[1]):
            print("FAIL the migrated resampler mode did not reach the audio")
            return 1

        # The same Lofi state loaded under a Lofi config and under a Legacy
        # config must both render as Lofi, and darker than an HQ state loaded
        # under the Legacy config.
        lofi_cfg = root / "mode2" / "NodalRed2x.xml"
        hq_cfg = root / "mode1" / "NodalRed2x.xml"
        lofi_state = root / "lofi.state"
        hq_state = root / "hq.state"
        render(probe, executable, lofi_cfg, ["--save-state", str(lofi_state)])
        render(probe, executable, hq_cfg, ["--save-state", str(hq_state)])
        legacy_cfg = root / "mode0" / "NodalRed2x.xml"
        before = legacy_cfg.read_text(encoding="utf-8")
        same = render(probe, executable, lofi_cfg, ["--load-state", str(lofi_state)])
        restored = render(probe, executable, legacy_cfg, ["--load-state", str(lofi_state)])
        restored_hq = render(probe, executable, legacy_cfg, ["--load-state", str(hq_state)])
        print(f"hf4_db lofi_state: on_lofi_config={same:.3f} on_legacy_config={restored:.3f}; "
              f"hq_state_on_legacy_config={restored_hq:.3f}")
        if abs(restored - same) > 1.2 or restored > restored_hq - 2.0 or restored > modes[0] - 2.0:
            print("FAIL a loaded state's resampler mode did not win over the config default")
            return 1
        if legacy_cfg.read_text(encoding="utf-8") != before:
            print("FAIL loading a state rewrote the config default")
            return 1
        if absent.exists():
            print("FAIL rendering without a click wrote a config file")
            return 1
    print("NODAL_RESAMPLER_MODES_PASS default-hq lofi-darker legacy-distinct migrated state-wins config-untouched")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
