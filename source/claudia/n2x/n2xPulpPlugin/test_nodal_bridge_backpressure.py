#!/usr/bin/env python3
"""The worker bridge keeps its latency exact under backpressure and never drops
at small host callbacks.

Test-hook build with the operator ROM; skips (77) otherwise. Each render is
the AU fast-pull probe with a held C4; the bridge reports its dropped blocks at
teardown (NODAL_TEST_BRIDGE). The onset of a note is compared with the onset of
the same note in a control render with the same latency, so the patch attack
cancels out (to within the launch-to-launch onset spread):

  * latency 8 blocks of 512 frames at 32- and 64-frame host callbacks, both
    real-time paced and pulled as fast as possible: no dropped block, no
    silent block after the onset, and the onset of the 512-frame control;
  * a worker stalled for 1.2 s under a real-time paced host (test hook
    PULP_NODAL_TEST_WORKER_STALL): blocks are dropped (the control that the
    stall bites), and a note played after the stall still starts exactly where
    it does without the stall, so the latency stayed pinned;
  * a worker stalled for 2 s with a note-on in a submitted block (30) and its
    note-off in a dropped one (100): the dropped block's MIDI is carried to
    the next submitted block, so the note ends released. The control without
    a note-off still sounds in the same window, so the window can see a hung
    note.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from nodal_test_config import config_env, write_config

# The emulator's oscillator phase and the patch attack move the first audible
# sample by up to ~80 frames between launches (as in the latency-blocks test);
# a lost or shifted block moves it by a multiple of the host callback or of
# 512 frames.
ONSET_TOLERANCE = 128


def render(probe: str, executable: str, config: Path, args: list[str], stall: str | None = None) -> dict:
    env = config_env(os.environ, config)
    env.pop("PULP_NODAL_TEST_WORKER_STALL", None)
    if stall:
        env["PULP_NODAL_TEST_WORKER_STALL"] = stall
    out = subprocess.run([probe, "--executable", executable, "--boot-s", "4", *args],
                         capture_output=True, text=True, env=env, timeout=600).stdout
    fast = re.search(r"FAST_PULL .*silent_blocks=(\d+) .*latency_samples=([\d.]+) onset_samples=(-?\d+)", out)
    bridge = re.findall(r"NODAL_TEST_BRIDGE dropped_blocks=(\d+) missed_frames=(\d+)", out)
    carry = re.findall(r"dropped_carry_events=(\d+)", out)
    windows = {m.group(1): float(m.group(2)) for m in re.finditer(r"WINDOW (\d+:\d+) rms=([\d.]+)", out)}
    if not fast or not bridge:
        raise SystemExit(f"render failed ({args}, stall={stall}):\n{out[-3000:]}")
    dropped = sum(int(d) for d, _ in bridge)
    return {"silent": int(fast.group(1)), "latency": float(fast.group(2)), "onset": int(fast.group(3)),
            "dropped": dropped, "carry_dropped": sum(int(c) for c in carry), "windows": windows, "out": out}


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    probe, executable = sys.argv[1], sys.argv[2]
    failures: list[str] = []
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        latency8 = write_config(root / "l8" / "NodalRed2x.xml", {"latencyBlocks": 8, "resamplerMode": 1})
        latency1 = write_config(root / "l1" / "NodalRed2x.xml", {"latencyBlocks": 1, "resamplerMode": 1})

        # Latency 8 at small host callbacks.
        base = ["--fast-pull-blocks", "120"]
        control = render(probe, executable, latency8, base)
        print(f"latency8 control: latency={control['latency']:.0f} onset={control['onset']} "
              f"dropped={control['dropped']}")
        if control["dropped"] or control["onset"] < 0:
            failures.append("latency 8 control render dropped blocks or never sounded")
        for frames in (64, 32):
            for paced in (False, True):
                args = base + ["--host-frames", str(frames)] + (["--paced"] if paced else [])
                r = render(probe, executable, latency8, args)
                label = f"latency8 host_frames={frames} {'paced' if paced else 'fast'}"
                print(f"{label}: onset={r['onset']} dropped={r['dropped']} silent_blocks={r['silent']}")
                if r["dropped"]:
                    failures.append(f"{label}: {r['dropped']} blocks dropped")
                if r["silent"]:
                    failures.append(f"{label}: {r['silent']} silent blocks after the onset")
                if abs(r["onset"] - control["onset"]) > ONSET_TOLERANCE:
                    failures.append(f"{label}: onset {r['onset']} != control {control['onset']}")

        # A stalled worker under a real-time host: the note at block 220 comes
        # after the stall (blocks ~20-125) and its backlog have cleared.
        stall_args = ["--fast-pull-blocks", "260", "--paced", "--first-note-block", "220"]
        steady = render(probe, executable, latency1, stall_args)
        stalled = render(probe, executable, latency1, stall_args, stall="20:1200")
        print(f"stall: steady onset={steady['onset']} dropped={steady['dropped']}; "
              f"stalled onset={stalled['onset']} dropped={stalled['dropped']}")
        if steady["dropped"]:
            failures.append("the unstalled control dropped blocks")
        if stalled["dropped"] == 0:
            failures.append("the 1.2 s stall dropped no block: the test did not create backpressure")
        if abs(stalled["onset"] - steady["onset"]) > ONSET_TOLERANCE:
            failures.append(f"after backpressure the onset moved: {stalled['onset']} != {steady['onset']}")

        # A note-off in a dropped block still releases the note.
        hang_args = ["--fast-pull-blocks", "320", "--paced", "--first-note-block", "30",
                     "--rms-window", "280:319"]
        held = render(probe, executable, latency1, hang_args, stall="20:2000")
        released = render(probe, executable, latency1, hang_args + ["--note-off-at", "100"], stall="20:2000")
        print(f"carry: held rms={held['windows'].get('280:319')} dropped={held['dropped']}; "
              f"note-off in a dropped block rms={released['windows'].get('280:319')} "
              f"dropped={released['dropped']} carry_dropped={released['carry_dropped']}")
        if held["windows"].get("280:319", 0.0) < 0.01:
            failures.append("the held-note control is silent: the window cannot see a hung note")
        if released["dropped"] < 60:
            failures.append("too few blocks dropped for block 100 to be among them")
        if released["windows"].get("280:319", 1.0) > 1e-4:
            failures.append("the note whose note-off was in a dropped block still sounds (hung)")
        if released["carry_dropped"]:
            failures.append(f"{released['carry_dropped']} carried events dropped")

    if failures:
        for failure in failures:
            print("FAIL", failure)
        return 1
    print("NODAL_BRIDGE_BACKPRESSURE_PASS latency8-32-64-no-drops stall-latency-pinned dropped-note-off-carried")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
