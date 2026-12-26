"""Shared paths for the wdos build package."""
from __future__ import annotations

from pathlib import Path

WDOS_DIR = Path(__file__).resolve().parents[1]
ROOT = WDOS_DIR.parents[1]

KERNEL_DIR = WDOS_DIR / "kernel"
RUNTIME_DIR = WDOS_DIR / "runtime"
PROGRAMS_DIR = WDOS_DIR / "programs"
LIBC_DIR = WDOS_DIR / "libc"
EXAMPLES_DIR = WDOS_DIR / "examples"
TREE_PORT_DIR = WDOS_DIR / "tree"
LUA_PORT_DIR = WDOS_DIR / "lua"
QUICKJS_PORT_DIR = WDOS_DIR / "quickjs"
CPROC_INCLUDE_DIR = WDOS_DIR / "include" / "cproc"

FS_DIR = ROOT / "Firmware" / "FileSystem"
DISK_DIR = ROOT / "Firmware" / "Disk"
KBD_DIR = ROOT / "Firmware" / "Keyboard"
BOOT_DIR = ROOT / "Firmware" / "BootLoader"
LIB_DIR = ROOT / "Lib"

M2_DIR = ROOT / ".repos" / "M2-Planet"
if not M2_DIR.exists():
    fallback_m2 = ROOT / ".repos" / "m2-planet"
    if fallback_m2.exists():
        M2_DIR = fallback_m2
M2LIBC_DIR = M2_DIR / "M2libc"
PICOLIBC_DIR = ROOT / ".repos" / "picolibc"
DEFAULT_PICOLIBC_BUILD = ROOT / ".temp" / "picolibc-wind-build"
QBE_DIR = ROOT / ".repos" / "QBE" / "QBE"
CPROC_DIR = ROOT / ".repos" / "QBE" / "CProc"
LUA_DIR = ROOT / ".repos" / "lua"
QUICKJS_DIR = ROOT / ".repos" / "quickjs"

DEFAULT_MANIFEST_PATH = WDOS_DIR / "build_manifest.json"


def resolve_repo_path(value: str | Path) -> Path:
    path = Path(value)
    if path.is_absolute():
        return path
    candidate = ROOT / path
    if not candidate.exists() and path.parts[:2] == (".repos", "M2-Planet"):
        alternate = ROOT.joinpath(".repos", "m2-planet", *path.parts[2:])
        if alternate.exists():
            return alternate
    return candidate
