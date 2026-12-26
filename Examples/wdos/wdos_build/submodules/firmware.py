"""BootLoader and keyboard firmware submodule."""
from __future__ import annotations

from pathlib import Path

from .. import runner
from ..model import BuildResult
from ..paths import resolve_repo_path


def build(builder, module: dict) -> BuildResult:
    outputs: dict[str, Path] = {}
    for item in module.get("outputs", []):
        source = resolve_repo_path(item["source"])
        image = builder.out_dir / f"{item['stem']}{item.get('suffix', '.img')}"
        runner.run([
            builder.windasm,
            str(source),
            "-o", str(image),
            "-e", item["entry"],
        ])
        outputs[item["role"]] = image
    return BuildResult(host=outputs)
