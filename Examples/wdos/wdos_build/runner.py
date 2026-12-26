"""Process and tool discovery helpers for wdos builds."""
from __future__ import annotations

import os
import shutil
import subprocess
from pathlib import Path

from .paths import ROOT


def find_tool(env_name: str, names: list[str], candidates: list[Path]) -> str:
    value = os.environ.get(env_name)
    if value:
        return value
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    for candidate in candidates:
        if candidate.exists():
            return str(candidate)
    raise SystemExit(f"wdos build: cannot find tool {names[0]} (set {env_name})")


def find_optional_tool(env_name: str, names: list[str], candidates: list[Path]) -> str | None:
    value = os.environ.get(env_name)
    if value:
        return value
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    for candidate in candidates:
        if candidate.exists():
            return str(candidate)
    return None


def run(command: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("  " + " ".join(command))
    result = subprocess.run(command, cwd=cwd, env=env)
    if result.returncode != 0:
        raise SystemExit(f"wdos build: command failed with exit code {result.returncode}")


def normalize_lines(data: bytes) -> bytes:
    return data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")


def command_works(command: list[str], *extra: str) -> bool:
    try:
        result = subprocess.run(
            [*command, *extra],
            cwd=ROOT,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
    except OSError:
        return False
    return result.returncode == 0
