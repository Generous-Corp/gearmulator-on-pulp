# Native Nodal AU audio probe

Build `native_nodal_au_audio_probe` with the native adapter. Supply a locally
owned Nodal ROM through `PULP_NODAL_ROM`; the probe does not contain firmware.
`--bundle` registers and opens the exact candidate AU executable in this
process, leaving the system-installed AU untouched.

```sh
PULP_NODAL_ROM=/absolute/path/to/nord_lead_2x.bin \
  /absolute/path/to/native_nodal_au_audio_probe \
  --bundle '/absolute/path/to/Native Nodal Proof.component/Contents/MacOS/Native Nodal Proof' \
  --fast --offline
```

Repeat with `--no-note` and expect zero nonzero samples. Without `--fast`, the
probe paces 512-frame blocks approximately in real time. `--offline` sets the
AU offline-render property; `--fast` alone does not assert that property.
`BLOCK_RESULT silent_note_blocks=N` counts whole silent blocks inside the held
note; an offline render fails on any. The realtime pacing (11 ms sleep per
11.6 ms block) runs slightly fast, so it only reports them.

## Idle wakeups

`native_nodal_au_idle_wakeups` (ctest `native_nodal_au_idle_wakeups`, label
`wakeups`, needs `PULP_NODAL_ROM`) renders 44.1 kHz / 512-frame blocks paced
exactly in real time and reports process wakeups per second, CPU per thread,
level, pitch and dropped blocks for three phases: idle, a held note, and the
transport stopped. The probe's own block timer accounts for ~86 wakeups/s.
Per-thread wakeups need root, so they are attributed by per-thread CPU and by
changing one thread at a time; `--executable` with the original's factory,
subtype and manufacturer measures it the same way. The `_poll_control` test
sets `PULP_NODAL_WORKER_IDLE_POLL_US=50` and must exceed the bounds; that
variable is a test hook, so the control exists only in a build configured with
`-DNODAL_TEST_HOOKS=ON` (see below).

`--load-threads N` adds N spinning default-QoS threads and `--rt-render` gives
the render thread a CoreAudio-like time-constraint policy, for measuring
dropped blocks under contention: for example
`--idle-s 0 --note-s 120 --load-threads $(sysctl -n hw.ncpu) --rt-render`.
`--host-workgroup` reads `kAudioUnitProperty_RenderContextObserver` and, when
the AU answers it, publishes a real CoreAudio work interval through it the way
the OS does (removing it before teardown) and reports the barrier time. An AU
built on an SDK whose AU v2 adapter has no render-context observer reports
`observer=absent`; its emulator worker then keeps the realtime fallback
(`nodal_workgroup.hpp`).

## Test hooks

Environment variables that change plug-in behaviour for tests (the polling
worker control, automation self-test logging, GUI probe receipts, router
debugging, the forced resize grip) are read through `NODAL_TEST_ENV` in
`nodal_test_hooks.hpp` and compiled only with `-DNODAL_TEST_HOOKS=ON`. The
default build contains none of their names. `tools/pulp/compliance/package_audit.py`
fails any bundle whose Mach-O files name one (`TEST_HOOK_NAMES`, which also
covers the A/B harness's `PULP_AB_` faults), and ctest
`native_nodal_au_test_hook_audit` runs that check on the built AU (in a hook
build it expects the names, as the audit's positive control). Data-location
overrides such as `PULP_NODAL_ROM` and `PULP_NODAL_PRESET_DIR` remain
configuration.

On 2026-10-15, the candidate AU executable with SHA-256
`06de8918594e847441b05d313651d9fb9d4d8be30a15e4c17cf24c26a1ae35cc`
at 44.1 kHz produced 234,994 nonzero note-window samples, peak 0.709042192,
and RMS 0.236328421 in fast offline mode. The matching no-note control
produced zero nonzero samples. Both runs printed the exact mapped candidate
path and returned success. The framework-free binary check passed.

This proves Audio Unit output from the candidate under the probe's MIDI and
offline-render conditions. It does not prove a Logic bounce, patch selection,
or audible parity with the original plug-in.

## Console and computer-control preflight

Before an interactive host run, execute
`python3 source/claudia/n2x/n2xPulpPlugin/macos_host_preflight.py` from the
repository root. It reads only the typed root `IOConsoleLocked` property and
completed console login. Exit 0 means unlocked, 2 means locked, and 3 means
unknown. Unknown is not evidence of a lock. Computer-control onboarding or
permission failures must be recorded separately. An unlocked console does not
prove that the host is playing or that the editor received any pointer events.

## Faster-than-real-time pull without the offline property

Some hosts bounce faster than real time without setting
`kAudioUnitProperty_OfflineRender`. The original renders its emulator inline,
so such a host just waits longer per call. The port detects the pull rate
(`nodal_pull_rate.hpp`: more than 2x real time over the last 8 calls, leaving
below 1.25x) and then waits for the worker as in an offline render; a live host
keeps the never-blocking path. ctest `native_nodal_au_fast_pull` pulls 400
blocks back to back with C4 held and requires every note block to sound at
C4's pitch.
