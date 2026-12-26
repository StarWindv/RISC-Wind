"""M2-Planet host compiler and guest runtime submodule."""
from __future__ import annotations

import os
from pathlib import Path

from .. import paths, runner
from ..model import BuildResult
from ..paths import resolve_repo_path


def build(builder, module: dict) -> BuildResult:
    if not paths.M2_DIR.exists():
        raise SystemExit("wdos build: .repos/M2-Planet is missing; M2-Planet cannot be built")
    if not paths.M2LIBC_DIR.exists():
        raise SystemExit("wdos build: M2libc not found under .repos/M2-Planet")

    override = os.environ.get("WDOS_HOST_M2")
    if override:
        host_m2 = Path(override)
    else:
        host_sources = [resolve_repo_path(relative) for relative in module["host_sources"]]
        host_cc = runner.find_optional_tool("WIND_HOST_CC", ["gcc", "cc", "clang"], [])
        if host_cc is None:
            raise SystemExit(
                "wdos build: cannot find a host C compiler for M2-Planet "
                "(set WIND_HOST_CC or WDOS_HOST_M2)"
            )
        host_m2 = builder.toolchain_dir / (
            "M2-Planet-host.exe" if os.name == "nt" else "M2-Planet-host"
        )
        relative_sources = []
        for source in host_sources:
            try:
                relative_sources.append(source.relative_to(paths.M2_DIR).as_posix())
            except ValueError:
                relative_sources.append(str(source))
        runner.run(
            [
                host_cc,
                "-O2",
                "-std=c99",
                "-D_GNU_SOURCE",
                "-I", ".",
                *relative_sources,
                "-o", str(host_m2),
            ],
            cwd=paths.M2_DIR,
        )

    guest_sources = [resolve_repo_path(relative) for relative in module.get("guest_sources", [])]
    bootstrap_sources = [
        resolve_repo_path(relative) for relative in module.get("bootstrap_sources", [])
    ]
    assembly = builder.toolchain_dir / "m2.s"
    arguments = [
        str(host_m2),
        "-A", "wind",
        "--expand-includes",
        "-I", paths.M2LIBC_DIR.as_posix(),
    ]
    for source in guest_sources + bootstrap_sources:
        arguments.extend(["-f", source.as_posix()])
    arguments.extend(["-o", assembly.as_posix()])
    runner.run(arguments, cwd=paths.ROOT)

    m2_object = builder.toolchain_dir / "m2.rwo"
    builder.assemble(assembly, m2_object)

    libc_cfg = module["libc_core"]
    libc_artifact = libc_cfg.get("artifact", "libc-core")
    libc_object = builder.toolchain_dir / f"{libc_artifact}.rwo"
    builder.assemble(resolve_repo_path(libc_cfg["source"]), libc_object)

    crt0_cfg = module["crt0"]
    crt0_artifact = crt0_cfg.get("artifact", "m2_crt0")
    crt0_object = builder.toolchain_dir / f"{crt0_artifact}.rwo"
    builder.assemble(resolve_repo_path(crt0_cfg["source"]), crt0_object)

    stem = module.get("output_stem", "m2")
    image = builder.image_output_path(stem, stem, default_suffix=".img")
    runner.run([
        builder.windld,
        "-T", str(resolve_repo_path(module["linker_script"])),
        "-o", str(image),
        "-e", "_start",
        str(m2_object),
        str(libc_object),
    ])

    installs = [
        builder.make_install_spec(image, "m2", stem, default_path="/", default_suffix=".img"),
        builder.make_install_spec(
            libc_object,
            libc_artifact,
            libc_artifact,
            default_path=libc_cfg.get("default_path", "/"),
            default_suffix=libc_cfg.get("default_suffix", ".rwo"),
        ),
        builder.make_install_spec(
            crt0_object,
            crt0_artifact,
            crt0_artifact,
            default_path=crt0_cfg.get("default_path", "/"),
            default_suffix=crt0_cfg.get("default_suffix", ".rwo"),
        ),
    ]
    for item in module.get("install_files", []):
        source = resolve_repo_path(item["source"])
        if not source.is_file() and item.get("optional", False):
            continue
        installs.append(builder.make_static_install(source, item["target"]))
    return BuildResult(installs=installs, host={"m2": image})
