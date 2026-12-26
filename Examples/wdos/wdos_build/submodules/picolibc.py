"""picolibc build, platform objects and staged runtime asset submodule."""
from __future__ import annotations

from ..model import BuildResult
from ..paths import resolve_repo_path
from . import staging


def build(builder, module: dict) -> BuildResult:
    builder.ensure_picolibc_build()
    installs = []
    default_path = module.get("platform_path", "/picolibc")
    default_suffix = module.get("platform_suffix", ".rwo")
    for entry, obj_path in builder.build_picolibc_platform_entries():
        artifact = entry.get("artifact", obj_path.stem)
        installs.append(builder.make_install_spec(
            obj_path,
            artifact,
            artifact,
            namespace="artifacts",
            default_path=entry.get("default_path", default_path),
            default_suffix=entry.get("default_suffix", default_suffix),
        ))

    for archive in module.get("archives", []):
        host_path = builder.picolibc_build / archive["host"]
        if not host_path.is_file():
            raise SystemExit(f"wdos build: picolibc archive is missing: {host_path}")
        artifact = archive["artifact"]
        stem = archive.get("stem", artifact)
        installs.append(builder.make_install_spec(
            host_path,
            artifact,
            stem,
            namespace="artifacts",
            default_path=archive.get("path", "/picolibc"),
            default_suffix=archive.get("suffix", ".a"),
        ))

    for tree in module.get("include_trees", []):
        source = resolve_repo_path(tree["source"])
        installs.extend(staging.stage_tree_installs(
            builder,
            source,
            tree["target"],
            tree.get("patterns", ["*"]),
            tree.get("exclude_prefixes", []),
        ))

    for item in module.get("extra_installs", []):
        if "build_file" in item:
            source = builder.picolibc_build / item["build_file"]
        else:
            source = resolve_repo_path(item["source"])
        if not source.is_file():
            if item.get("optional", False):
                continue
            raise SystemExit(f"wdos build: picolibc staged file is missing: {source}")
        installs.append(builder.make_static_install(source, item["target"]))
    return BuildResult(installs=installs)
