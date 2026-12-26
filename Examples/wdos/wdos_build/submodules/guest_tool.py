"""Generic multi-source picolibc-linked guest tool images."""
from __future__ import annotations

from .. import paths
from ..model import BuildResult
from ..paths import resolve_repo_path


def _flag_context(builder, module: dict) -> dict[str, str]:
    del builder
    context = {
        "ROOT": paths.ROOT.as_posix(),
        "WDOS": paths.WDOS_DIR.as_posix(),
    }
    version_from = module.get("version_from")
    if version_from:
        version_path = resolve_repo_path(version_from)
        if version_path.is_file():
            context["VERSION"] = version_path.read_text(encoding="ascii").strip()
        else:
            context["VERSION"] = module.get("default_version", "")
    return context


def _expand_flags(tokens: list[str], context: dict[str, str]) -> list[str]:
    expanded = []
    for token in tokens:
        value = str(token)
        for key, replacement in context.items():
            value = value.replace(f"${key}", replacement)
        expanded.append(value)
    return expanded


def build(builder, module: dict) -> BuildResult:
    context = _flag_context(builder, module)
    common_flags = _expand_flags(module.get("common_flags", []), context)
    objects = []
    for index, entry in enumerate(module.get("sources", [])):
        if isinstance(entry, str):
            path_text = entry
            extra_flags: list[str] = []
            fallback = None
        else:
            path_text = entry["path"]
            extra_flags = entry.get("flags", [])
            fallback = entry.get("fallback")
        source = resolve_repo_path(path_text)
        if not source.is_file() and fallback:
            source = resolve_repo_path(fallback)
        if not source.is_file():
            raise SystemExit(
                f"wdos build: submodule '{module['id']}' source is missing: {path_text}"
            )
        output = builder.toolchain_dir / f"{module['id']}_{index:02d}_{source.stem}.rwo"
        flags = common_flags + _expand_flags(extra_flags, context)
        builder.compile_wind_c(source, output, flags or None)
        objects.append(output)

    stem = module.get("output_stem", module["id"])
    artifact_id = module.get("artifact", stem)
    default_path = module.get("default_path", "/")
    default_suffix = module.get("default_suffix", ".img")
    image = builder.image_output_path(
        artifact_id,
        stem,
        namespace="artifacts",
        default_path=default_path,
        default_suffix=default_suffix,
    )
    linker_script = (
        resolve_repo_path(module["linker_script"])
        if module.get("linker_script")
        else None
    )
    builder.link_picolibc_image(image, objects, linker_script)

    installs = [
        builder.make_install_spec(
            image,
            artifact_id,
            stem,
            namespace="artifacts",
            default_path=default_path,
            default_suffix=default_suffix,
        )
    ]
    for item in module.get("install_files", []):
        source = resolve_repo_path(item["source"])
        if not source.is_file() and item.get("optional", False):
            continue
        if not source.is_file():
            raise SystemExit(
                f"wdos build: submodule '{module['id']}' install file is missing: {item['source']}"
            )
        installs.append(builder.make_static_install(source, item["target"]))
    return BuildResult(installs=installs, host={module["id"]: image})
