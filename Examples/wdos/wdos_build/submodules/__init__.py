"""Data-driven submodule handlers."""
from __future__ import annotations

from ..manifest import validate_module_files
from ..model import BuildResult
from . import firmware, guest_tool, kernel, m2, picolibc, programs, staging

_HANDLERS = {
    "kernel": kernel.build,
    "firmware": firmware.build,
    "programs": programs.build,
    "m2": m2.build,
    "stage_tree": staging.build_stage_tree,
    "stage_glob": staging.build_stage_glob,
    "picolibc_tool": guest_tool.build,
    "picolibc": picolibc.build,
}


def build_module(builder, module: dict) -> BuildResult:
    validate_module_files(module)
    handler = _HANDLERS.get(module["kind"])
    if handler is None:
        raise SystemExit(
            f"wdos build: submodule '{module['id']}' has unknown kind '{module['kind']}'"
        )
    return handler(builder, module)
