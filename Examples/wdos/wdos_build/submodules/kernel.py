"""Kernel image submodule."""
from __future__ import annotations

from pathlib import Path

from .. import runner
from ..model import BuildResult
from ..paths import resolve_repo_path


def build(builder, module: dict) -> BuildResult:
    objects: list[Path] = []
    main_source = module.get("main_source")
    for relative in module.get("c_sources", []):
        source = resolve_repo_path(relative)
        output = builder.obj_dir / f"{source.stem}.rwo"
        extra = None
        if relative == main_source:
            stack_top = int(str(module.get("stack_top", "0x500000")), 0)
            extra = [
                "--start", str(module.get("entry", "entry")),
                "--stack-top", str(stack_top),
            ]
        builder.compile_c(source, output, extra)
        objects.append(output)
    for relative in module.get("asm_sources", []):
        source = resolve_repo_path(relative)
        output = builder.obj_dir / f"{Path(relative).stem}.rwo"
        builder.assemble(source, output)
        objects.append(output)
    linker_script = resolve_repo_path(module["linker_script"])
    image = builder.out_dir / module.get("output", "wdos.img")
    runner.run([
        builder.windld,
        "-T", str(linker_script),
        "-o", str(image),
        "-e", "_start",
        *[str(item) for item in objects],
    ])
    return BuildResult(host={"kernel": image})
