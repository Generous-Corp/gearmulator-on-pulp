"""Test fixtures for the shared config file (NodalRed2x.xml).

The plug-in reads its user-level defaults from the file PULP_NODAL_CONFIG_PATH
names; tests point it at a file of their own so the operator's config is never
read or written. The format is the JUCE PropertiesFile XML the original writes.
"""
from __future__ import annotations

from pathlib import Path
from xml.sax.saxutils import quoteattr


def write_config(path: Path, values: dict[str, object]) -> Path:
    """Writes a NodalRed2x.xml holding `values` (keys in the given order)."""
    lines = ['<?xml version="1.0" encoding="UTF-8"?>', "", "<PROPERTIES>"]
    for key, value in values.items():
        lines.append(f"  <VALUE name={quoteattr(key)} val={quoteattr(str(value))}/>")
    lines.append("</PROPERTIES>")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def config_env(env: dict[str, str], path: Path) -> dict[str, str]:
    """`env` with the plug-in pointed at the config file `path`."""
    env = dict(env)
    env["PULP_NODAL_CONFIG_PATH"] = str(path)
    return env
