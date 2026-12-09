#!/usr/bin/env python3
"""Fail when a product test source is not run by the production configuration.

Parses CMakeLists.txt statically (add_executable / add_test / foreach) and
requires every test_*.cpp, test_*.mm and test_*.py in this directory to be run
by an add_test() that is not behind an optional-only switch (NODAL_RML_HOST_PROBE,
NODAL_ROM). Tests that genuinely need a GUI host, a built probe plus plug-in, or
an operator ROM are listed in ALLOWLIST with the reason; an allowlist entry that
no longer matches a file, or that is registered after all, also fails so the
list cannot rot.
"""
from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

OPTIONAL_SWITCHES = ("NODAL_RML_HOST_PROBE", "NODAL_ROM")

ALLOWLIST = {
    # Harnesses that take <probe> <plug-in> <output> arguments and drive a real
    # GUI session or the operator-supplied ROM; they cannot run unattended.
    "test_footer_knobs_pages.py": "drives the CLAP GUI probe (needs probe, plug-in, GUI session)",
    "test_gui_browser_tree_search.py": "drives the CLAP GUI probe (needs probe, plug-in, GUI session)",
    "test_gui_choices.py": "drives the CLAP GUI probe (needs probe, plug-in, GUI session)",
    "test_gui_routes.py": "drives the CLAP GUI probe (needs probe, plug-in, GUI session)",
    "test_performance_gui_routes.py": "drives the CLAP GUI probe (needs probe, plug-in, GUI session)",
    "test_nodal_master_audio.py": "needs PULP_NODAL_ROM and the installed CLAP",
    "test_nodal_octave_audio.py": "needs PULP_NODAL_ROM and the installed CLAP",
    "test_nodal_preset_audio.py": "needs PULP_NODAL_ROM and the built preset probe",
    # Real-ROM / real-host probes registered only when an operator ROM is given.
    "test_au_audio_probe.cpp": "tool taking <AU executable> arguments; driven by the audio receipts",
    "test_au_ui_comparison_probe.mm": "tool taking <AU executable> and output arguments; driven by the A/B receipts",
    "test_rml_document_scripts.cpp": "known-failing diagnostic of missing document-script forwarding in the pinned SDK; kept visible, not gating",
    "test_nodal_rml_host_probe.cpp": "ROM-backed host probe, optional by design (NODAL_RML_HOST_PROBE)",
}


def statements(text: str):
    """Yield (command, argument_text, guards) for each CMake command."""
    stack: list[tuple[str, str]] = []  # (kind, condition)
    buf = ""
    depth = 0
    for raw in text.splitlines():
        line = raw.split("#", 1)[0] if '"' not in raw.split("#", 1)[0][-1:] else raw
        if not buf.strip() and not line.strip():
            continue
        buf += " " + line
        depth += line.count("(") - line.count(")")
        if depth > 0:
            continue
        m = re.match(r"\s*([A-Za-z_]+)\s*\((.*)\)\s*$", buf, re.S)
        buf, depth = "", 0
        if not m:
            continue
        cmd, args = m.group(1).lower(), m.group(2).strip()
        if cmd in ("if", "foreach", "function", "macro", "while"):
            yield cmd, args, tuple(c for k, c in stack if k == "if")
            stack.append((cmd, args))
        elif cmd in ("endif", "endforeach", "endfunction", "endmacro", "endwhile"):
            if stack:
                stack.pop()
            yield cmd, args, tuple(c for k, c in stack if k == "if")
        elif cmd in ("else", "elseif"):
            if stack and stack[-1][0] == "if":
                stack[-1] = ("if", ("NOT(" + stack[-1][1] + ")") if cmd == "else"
                             else "NOT(" + stack[-1][1] + ") AND " + args)
            yield cmd, args, tuple(c for k, c in stack if k == "if")
        else:
            foreach = [c for k, c in stack if k == "foreach"]
            yield cmd, args, tuple(c for k, c in stack if k == "if") + tuple(
                "FOREACH:" + f for f in foreach)


def analyze(cmake_text: str, sources: list[str]):
    """Return {source: 'ok' | 'unregistered' | 'optional:<switch>'}."""
    target_sources: dict[str, set[str]] = {}
    test_statements: list[tuple[str, tuple[str, ...]]] = []
    variables: dict[str, str] = {}
    for cmd, args, guards in statements(cmake_text):
        if cmd == "set":
            parts = args.split(None, 1)
            if len(parts) == 2:
                variables[parts[0]] = parts[1].strip().strip('"')
        elif cmd in ("add_executable", "add_library"):
            tokens = args.split()
            if tokens:
                target_sources.setdefault(tokens[0], set()).update(tokens[1:])
        elif cmd in ("add_test", "add_custom_command", "add_custom_target"):
            # Custom commands run during the build and fail it, so a script or
            # probe invoked there is an always-on gate.
            test_statements.append((args, guards))

    def expand(args: str, guards: tuple[str, ...]):
        """Expand a foreach(var IN ITEMS ...) around this add_test, else once."""
        loops = [g[len("FOREACH:"):] for g in guards if g.startswith("FOREACH:")]
        plain = tuple(g for g in guards if not g.startswith("FOREACH:"))
        if not loops:
            yield args, plain
            return
        m = re.match(r"(\w+)\s+IN\s+ITEMS\s+(.*)", loops[-1], re.S)
        if not m:
            yield args, plain
            return
        var, items = m.group(1), m.group(2).split()
        for item in items:
            local = dict(variables)
            local[var] = item
            text = args
            for _ in range(4):
                text = re.sub(r"\$\{(\w+)\}", lambda k: local.get(k.group(1), k.group(0)), text)
                local = {k: re.sub(r"\$\{(\w+)\}", lambda k2: local.get(k2.group(1), k2.group(0)), v)
                         for k, v in local.items()}
            yield text, plain

    registered: dict[str, set[str]] = {}  # source -> optional switches seen ('' = always)
    for args, guards in test_statements:
        for text, plain in expand(args, guards):
            switch = next((s for s in OPTIONAL_SWITCHES if any(s in g for g in plain)), "")
            tokens = re.split(r"[\s;]+", text)
            for token in tokens:
                token = token.strip('"')
                # A test may run a probe by its generator-expression path.
                generated = re.fullmatch(r"\$<TARGET_FILE:(\w+)>", token)
                if generated:
                    token = generated.group(1)
                for target, srcs in target_sources.items():
                    if token == target:
                        for s in srcs:
                            registered.setdefault(Path(s).name, set()).add(switch)
                registered.setdefault(Path(token).name, set()).add(switch)

    result = {}
    for source in sources:
        seen = registered.get(source)
        if not seen:
            result[source] = "unregistered"
        elif "" in seen:
            result[source] = "ok"
        else:
            result[source] = "optional:" + sorted(seen)[0]
    return result


def env_violations(cmake_text: str) -> list[str]:
    """DYLD_LIBRARY_PATH in a test registration makes ImageIO load Homebrew's
    libpng and fault on the first PNG decode; only the fallback variable is allowed."""
    bad = []
    for number, raw in enumerate(cmake_text.splitlines(), 1):
        code = raw.split("#", 1)[0]
        if re.search(r"DYLD_LIBRARY_PATH", code):
            bad.append(f"CMakeLists.txt:{number}: sets DYLD_LIBRARY_PATH (use DYLD_FALLBACK_LIBRARY_PATH)")
    return bad


ASSERT_CALL = re.compile(r"(?<![A-Za-z0-9_])assert\s*\(")


def code_only(text: str) -> str:
    """Blank out comments, string/char literals and raw strings, keeping line breaks."""
    out, i, state, raw_end = [], 0, "n", ""
    while i < len(text):
        ch = text[i]
        if state == "n":
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if m:
                raw_end, state = ")" + m.group(1) + '"', "raw"
                out.append(" " * len(m.group(0))); i += len(m.group(0)); continue
            if text.startswith("//", i): state = "lc"; out.append(" "); i += 1; continue
            if text.startswith("/*", i): state = "bc"; out.append("  "); i += 2; continue
            if ch == '"': state = "str"; out.append(" "); i += 1; continue
            if ch == "'": state = "chr"; out.append(" "); i += 1; continue
            out.append(ch); i += 1; continue
        if state in ("str", "chr"):
            if ch == "\\": out.append("  "); i += 2; continue
            if (state == "str" and ch == '"') or (state == "chr" and ch == "'"): state = "n"
            out.append(" " if ch != "\n" else ch); i += 1; continue
        if state == "raw":
            if text.startswith(raw_end, i):
                state = "n"; out.append(" " * len(raw_end)); i += len(raw_end); continue
            out.append(ch if ch == "\n" else " "); i += 1; continue
        if state == "lc":
            if ch == "\n": state = "n"
            out.append(ch if ch == "\n" else " "); i += 1; continue
        if state == "bc":
            if text.startswith("*/", i): state = "n"; out.append("  "); i += 2; continue
            out.append(ch if ch == "\n" else " "); i += 1; continue
    return "".join(out)


def assert_violations(directory: Path) -> list[str]:
    """assert() compiles out under NDEBUG, so a test that relies on it cannot fail
    in a Release build (and any side effect inside it never runs). Test sources
    must use NODAL_REQUIRE from nodal_test_require.hpp. Literals (for example Lua
    scripts that call assert) are ignored."""
    bad = []
    candidates = sorted({p for pattern in ("test_*.cpp", "test_*.mm", "*_test.cpp", "*_test.hpp",
                                           "*_probe.cpp")
                         for p in directory.glob(pattern)})
    for path in candidates:
        code = code_only(path.read_text(encoding="utf-8", errors="replace"))
        for number, line in enumerate(code.splitlines(), 1):
            if ASSERT_CALL.search(line):
                bad.append(f"{path.name}:{number}: assert( in a test (compiled out by NDEBUG); use NODAL_REQUIRE")
    return bad


def check(directory: Path) -> int:
    text = (directory / "CMakeLists.txt").read_text(encoding="utf-8")
    sources = sorted(p.name for pattern in ("test_*.cpp", "test_*.mm", "test_*.py")
                     for p in directory.glob(pattern))
    result = analyze(text, sources)
    problems = env_violations(text) + assert_violations(directory)
    for source, state in result.items():
        if source in ALLOWLIST:
            if state == "ok":
                problems.append(f"{source}: allowlisted but already registered always-on; remove the entry")
            continue
        if state != "ok":
            problems.append(f"{source}: {state} (not run by the production configuration; "
                            "register it or add it to ALLOWLIST with a reason)")
    for name in ALLOWLIST:
        if name not in result:
            problems.append(f"{name}: allowlist entry has no matching file")
    if problems:
        print("\n".join("test registration: " + p for p in problems), file=sys.stderr)
        return 1
    ok = sum(1 for s, v in result.items() if v == "ok")
    print(f"test registration: PASS ({ok} always-on, {len(ALLOWLIST)} allowlisted, {len(result)} test sources)")
    return 0


def self_test() -> int:
    cmake = """
add_executable(a_test test_a.cpp)
add_test(NAME a COMMAND a_test)
add_executable(b_test test_b.cpp)
add_executable(c_test test_c.cpp)
if(NODAL_RML_HOST_PROBE)
  add_test(NAME c COMMAND c_test)
endif()
foreach(proof IN ITEMS d)
  set(t "native_${proof}_test")
  add_test(NAME ${t} COMMAND ${t})
endforeach()
add_executable(native_d_test test_d.cpp)
add_test(NAME py COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_e.py)
if(NODAL_ROM)
  add_test(NAME f COMMAND test_f.py)
endif()
"""
    got = analyze(cmake, ["test_a.cpp", "test_b.cpp", "test_c.cpp", "test_d.cpp", "test_e.py",
                          "test_f.py", "test_missing.cpp"])
    expected = {"test_a.cpp": "ok", "test_b.cpp": "unregistered",
                "test_c.cpp": "optional:NODAL_RML_HOST_PROBE", "test_d.cpp": "ok",
                "test_e.py": "ok", "test_f.py": "optional:NODAL_ROM",
                "test_missing.cpp": "unregistered"}
    if got != expected:
        print(f"self-test FAIL\n got      {got}\n expected {expected}", file=sys.stderr)
        return 1
    control = 'set_tests_properties(x PROPERTIES ENVIRONMENT "DYLD_LIBRARY_PATH=/opt/homebrew/lib")'
    if not env_violations(control):
        print("self-test FAIL: DYLD_LIBRARY_PATH was not caught", file=sys.stderr)
        return 1
    if env_violations('# comment mentions DYLD_LIBRARY_PATH\nset(DYLD_FALLBACK_LIBRARY_PATH x)'):
        print("self-test FAIL: comment or fallback variable flagged", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory() as directory:
        d = Path(directory)
        (d / "test_bad.cpp").write_text("int main() {\n  assert(1 == 2);\n}\n")
        (d / "test_ok.cpp").write_text('// assert(x) in a comment\nstatic_assert(true);\nconst char* lua = R"(assert(1))";\nconst char* s = "assert(2)";\nint main() { NODAL_REQUIRE(true); }\n')
        found = assert_violations(d)
        if len(found) != 1 or not found[0].startswith("test_bad.cpp:2"):
            print(f"self-test FAIL: assert lint wrong: {found}", file=sys.stderr)
            return 1
    print("test registration self-test: PASS (unregistered and optional-only sources are caught)")
    return 0


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        raise SystemExit(self_test())
    raise SystemExit(check(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent))
