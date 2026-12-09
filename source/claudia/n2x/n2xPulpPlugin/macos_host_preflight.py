#!/usr/bin/env python3
"""Read console availability without mistaking unrelated registry text for a lock.

This checks the local console only. Computer-control onboarding, Accessibility,
screen capture permission, host playback, and editor rendering are separate gates.
"""
import json
import plistlib
import subprocess


def classify_console(registry):
    if isinstance(registry, list):
        registry = registry[0] if len(registry) == 1 else None
    if not isinstance(registry, dict):
        return {"console": "unknown", "reason": "missing root registry object"}
    locked = registry.get("IOConsoleLocked")
    if locked is True:
        return {"console": "locked", "reason": "root IOConsoleLocked is true"}
    if locked is not False:
        return {"console": "unknown", "reason": "root IOConsoleLocked is not a boolean"}
    users = registry.get("IOConsoleUsers", [])
    if not isinstance(users, list):
        users = []
    active = any(isinstance(user, dict)
                 and user.get("kCGSSessionOnConsoleKey") is True
                 and user.get("kCGSessionLoginDoneKey") is True for user in users)
    if not active:
        return {"console": "unknown", "reason": "no completed on-console login"}
    return {"console": "unlocked", "reason": "root unlocked and console login complete"}


def main():
    try:
        result = subprocess.run(["ioreg", "-a", "-n", "Root", "-d1"],
                                check=True, capture_output=True, timeout=10)
        report = classify_console(plistlib.loads(result.stdout))
    except (OSError, ValueError, plistlib.InvalidFileException,
            subprocess.SubprocessError) as exc:
        report = {"console": "unknown", "reason": str(exc)}
    report["computer_control"] = "not_checked"
    report["host_playback"] = "not_checked"
    print(json.dumps(report, indent=2))
    return {"unlocked": 0, "locked": 2, "unknown": 3}[report["console"]]


if __name__ == "__main__":
    raise SystemExit(main())
