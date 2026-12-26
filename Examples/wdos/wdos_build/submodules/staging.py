"""Static file staging submodules."""
from __future__ import annotations

from .. import runner
from ..manifest import join_dos_path
from ..model import BuildResult, InstallSpec
from ..paths import resolve_repo_path


def stage_tree_installs(
    builder,
    source,
    target: str,
    patterns: list[str] | tuple[str, ...] = ("*",),
    exclude_prefixes: list[str] | tuple[str, ...] = (),
) -> list[InstallSpec]:
    installs: list[InstallSpec] = []
    seen: set[str] = set()
    excluded = set(exclude_prefixes)
    for pattern in patterns:
        for path in sorted(source.rglob(pattern)):
            if not path.is_file():
                continue
            relative = path.relative_to(source)
            if relative.parts and relative.parts[0] in excluded:
                continue
            key = relative.as_posix()
            if key in seen:
                continue
            seen.add(key)
            installs.append(builder.make_static_install(
                path,
                join_dos_path(target, key),
            ))
    return installs


def build_stage_tree(builder, module: dict) -> BuildResult:
    source = resolve_repo_path(module["source"])
    installs = stage_tree_installs(
        builder,
        source,
        module["target"],
        module.get("patterns", ["*"]),
        module.get("exclude_prefixes", []),
    )
    if not installs:
        raise SystemExit(f"wdos build: submodule '{module['id']}' staged no files from {source}")
    return BuildResult(installs=installs)


def build_stage_glob(builder, module: dict) -> BuildResult:
    source = resolve_repo_path(module["source"])
    target = module["target"]
    installs: list[InstallSpec] = []
    seen: set[str] = set()
    for pattern in module.get("patterns", ["*"]):
        for path in sorted(source.glob(pattern)):
            if not path.is_file() or path.name in seen:
                continue
            seen.add(path.name)
            installs.append(builder.make_static_install(
                path,
                join_dos_path(target, path.name),
            ))
    if not installs:
        raise SystemExit(f"wdos build: submodule '{module['id']}' staged no files from {source}")
    return BuildResult(installs=installs)
