"""Strict CLAP scan readiness for importer host proof, without patching Pulp.

REAPER publishes a bundle section and timestamp before scan completion. Only
an exact descriptor entry proves registration; editor insertion remains a
separate handshake. This adapter preserves the shared harness's owned process
lifecycle and stops at an incomplete scan instead of launching another scan.
"""
import configparser
import hashlib
import json
from pathlib import Path
import subprocess
import time


def registered_clap(cache_text: str, bundle_name: str, plugin_id: str) -> bool:
    """Observed REAPER schema: [bundle.clap], descriptor.id=flags|display name."""
    parser = configparser.ConfigParser(interpolation=None, delimiters=('=',))
    parser.optionxform = str  # CLAP IDs are exact, case-sensitive identities.
    try:
        parser.read_string(cache_text)
        if parser.defaults():
            return False  # Registration must be authored in the bundle section.
        value = parser.get(bundle_name, plugin_id, raw=True, fallback='')
    except configparser.Error:
        return False
    flags, separator, label = value.partition('|')
    return bool(separator and flags.isascii() and flags.isdecimal() and label.strip())


def cache_registration(portable: Path, bundle_name: str, plugin_id: str):
    for path in sorted(portable.glob('reaper-*clap*.ini')):
        try:
            content = path.read_bytes()
            if registered_clap(content.decode('utf-8', errors='replace'), bundle_name, plugin_id):
                return path.name, hashlib.sha256(content).hexdigest()
        except OSError:
            continue
    return None


class StrictClapReadiness:
    """Mixin composed with the installed shared ReaperSession at runtime."""

    def retain_scan(self, evidence):
        output = self.args.output
        for cache in self.portable.glob('reaper-*clap*.ini'):
            try:
                (output / cache.name).write_bytes(cache.read_bytes())
            except OSError as error:
                evidence.setdefault('retention_errors', []).append(str(error))
        (output / 'scan-readiness.json').write_text(json.dumps(evidence, indent=2) + '\n')
        (output / 'scan-host.log').write_text(self.captured_log())

    def run_until_fx_shown(self, env: dict, status: Path, script: Path):
        smoke = self.smoke_module
        evidence = dict(status='INCOMPLETE', plugin_id=self.args.plugin_id,
                        bundle=Path(self.args.plugin_path).name)
        warm = None
        started = time.monotonic()
        ready = False
        try:
            with open(self.reaper_out, 'w') as output:
                warm = subprocess.Popen(
                    [str(self.reaper), '-cfgfile', str(self.portable / 'reaper.ini')],
                    stdout=output, stderr=subprocess.STDOUT, env=env)
            deadline = started + self.args.timeout
            previous = None
            while time.monotonic() < deadline:
                if warm.poll() is not None:
                    evidence.update(status='SCAN_PROCESS_EXITED', exit_code=warm.returncode)
                    break
                registration = cache_registration(self.portable, evidence['bundle'], self.args.plugin_id)
                if registration is not None and registration == previous:
                    ready = True
                    evidence.update(status='REGISTERED', cache=registration[0], sha256=registration[1])
                    break
                previous = registration
                time.sleep(0.5)
            if not ready and evidence['status'] == 'INCOMPLETE':
                evidence['status'] = 'SCAN_TIMEOUT'
        finally:
            if warm is not None:
                smoke.stop_reaper_process(warm)
            evidence['elapsed_seconds'] = time.monotonic() - started
            self.retain_scan(evidence)
        if not ready:
            smoke.log('Exact CLAP ID was not registered before scan ended — INCONCLUSIVE.')
            return smoke.EXIT_INCONCLUSIVE

        # Reuse the shared owned-process cleanup and the existing Lua handshake.
        # A registered cache alone never counts as a successful editor launch.
        with open(self.reaper_out, 'a') as output:
            self.proc = subprocess.Popen(
                [str(self.reaper), '-cfgfile', str(self.portable / 'reaper.ini'), str(script)],
                stdout=output, stderr=subprocess.STDOUT, env=env)
        deadline = time.monotonic() + self.args.timeout
        while time.monotonic() < deadline:
            if status.exists():
                handshake = status.read_text().strip()
                if handshake.startswith('FX_SHOWN'):
                    return None
                if handshake.startswith(('FX_NOT_FOUND', 'FX_EDITOR_MISSING')):
                    return smoke.EXIT_INCONCLUSIVE
            if self.proc.poll() is not None:
                return smoke.EXIT_INCONCLUSIVE
            time.sleep(0.5)
        smoke.log('Registered CLAP did not show its editor before timeout — INCONCLUSIVE.')
        return smoke.EXIT_INCONCLUSIVE


def create_clap_session(smoke, reaper: Path, args):
    class Session(StrictClapReadiness, smoke.ReaperSession):
        smoke_module = smoke
    return Session(reaper, args)
