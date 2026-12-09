#!/usr/bin/env python3
"""Self-test: the gearmulator field is merged, matches N2X_ROOT's HEAD, and reads "unknown" off git."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import nodal_build_info_gearmulator as G  # noqa: E402


def bundle(root: Path) -> Path:
    b = root / "X.component"
    (b / "Contents" / "Resources").mkdir(parents=True)
    G.build_info_path(b).write_text(json.dumps({"schema": "pulp.build-info.v1", "product": {"source_git_sha": "a" * 40}}))
    return b


def main() -> int:
    failures = []
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        repo = d / "gm"
        repo.mkdir()
        run = lambda *a: subprocess.run(["git", "-C", str(repo), *a], check=True, capture_output=True)  # noqa: E731
        run("init", "-q"); (repo / "f.txt").write_text("x")
        run("add", "f.txt"); run("-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-m", "c")
        head = subprocess.run(["git", "-C", str(repo), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        b = bundle(d / "b1")
        if G.merge(b, repo) != 0:
            failures.append("merge failed")
        info = json.loads(G.build_info_path(b).read_text())
        if info.get("gearmulator", {}).get("source_git_sha") != head or info["gearmulator"].get("dirty") is not False:
            failures.append(f"field wrong: {info.get('gearmulator')}")
        if info.get("product", {}).get("source_git_sha") != "a" * 40:
            failures.append("merge damaged the SDK fields")
        if G.check(b, repo) != 0:
            failures.append("check rejected a matching bundle")
        (repo / "f.txt").write_text("changed")  # tracked modification -> dirty
        G.merge(b, repo)
        if json.loads(G.build_info_path(b).read_text())["gearmulator"]["dirty"] is not True:
            failures.append("dirty tree not flagged")
        run("-c", "user.email=t@t", "-c", "user.name=t", "commit", "-q", "-am", "c2")
        if G.check(b, repo) == 0:
            failures.append("check accepted a bundle built from another commit (control)")
        plain = d / "plain"; plain.mkdir()
        b2 = bundle(d / "b2")
        G.merge(b2, plain)
        g2 = json.loads(G.build_info_path(b2).read_text())["gearmulator"]
        if g2["source_git_sha"] != "unknown" or g2["dirty"] is not None:
            failures.append(f"non-git N2X_ROOT not recorded as unknown: {g2}")
        if G.check(b2, plain) == 0:
            failures.append("check accepted unknown")
    for f in failures:
        print("FAIL", f)
    print("PASS" if not failures else f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
