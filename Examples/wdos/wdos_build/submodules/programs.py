"""Sample program submodule."""
from __future__ import annotations

import sys
from pathlib import Path

from .. import runner
from ..model import BuildResult
from ..paths import resolve_repo_path


def build(builder, module: dict) -> BuildResult:
    source_dir = resolve_repo_path(module["source_dir"])
    pattern = module.get("source_glob", "*.c")
    sources = sorted(path for path in source_dir.glob(pattern) if path.is_file())
    if not sources:
        raise SystemExit(f"wdos build: no program sources matched {source_dir / pattern}")

    crt0 = builder.obj_dir / "app_crt0.rwo"
    builder.assemble(resolve_repo_path(module["crt0"]), crt0)
    runtime_objects: list[Path] = []
    for relative in module.get("runtime_libraries", []):
        source = resolve_repo_path(relative)
        output = builder.obj_dir / f"{source.stem}.rwo"
        builder.assemble(source, output)
        runtime_objects.append(output)

    linker_script = resolve_repo_path(module["linker_script"])
    default_path = module.get("default_path", "/")
    default_suffix = module.get("default_suffix", ".img")
    installs = []
    for source in sources:
        name = source.stem
        obj = builder.obj_dir / f"{name}.rwo"
        builder.compile_c(source, obj)
        image = builder.image_output_path(
            name,
            name,
            namespace="programs",
            default_path=default_path,
            default_suffix=default_suffix,
        )
        runner.run([
            builder.windld,
            "-T", str(linker_script),
            "-o", str(image),
            "-e", "_start",
            str(obj),
            str(crt0),
            *[str(item) for item in runtime_objects],
        ])
        installs.append(builder.make_install_spec(
            image,
            name,
            name,
            namespace="programs",
            default_path=default_path,
            default_suffix=default_suffix,
        ))
    return BuildResult(installs=installs)
