"""JSON build manifest loading, submodule selection and file layout resolution."""
from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from .paths import DEFAULT_MANIFEST_PATH, resolve_repo_path


@dataclass(frozen=True)
class ResolvedLayout:
    directory: str
    suffix: str

    def dos_path(self, stem: str) -> str:
        name = f"{stem}{self.suffix}"
        return f"/{name}" if self.directory == "/" else f"{self.directory}/{name}"


@dataclass
class Selection:
    selected: list[dict[str, Any]]
    skipped: list[tuple[str, str]]
    group_skips: dict[str, str]


def _read_json(path: Path) -> dict[str, Any]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise SystemExit(f"wdos build: build config not found: {path}") from None
    except json.JSONDecodeError as error:
        raise SystemExit(f"wdos build: invalid JSON in {path}: {error}") from None
    if not isinstance(data, dict):
        raise SystemExit(f"wdos build: build config must be a JSON object: {path}")
    return data


def _deep_merge(base: Any, override: Any) -> Any:
    if isinstance(base, dict) and isinstance(override, dict):
        merged = dict(base)
        for key, value in override.items():
            merged[key] = _deep_merge(base.get(key), value) if key in base else value
        return merged
    return override


def normalize_dos_directory(raw: str) -> str:
    text = raw.replace("\\", "/").strip()
    parts: list[str] = []
    for part in text.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            raise SystemExit(f"wdos build: invalid DOS layout path '{raw}'")
        parts.append(part)
    if not parts:
        return "/"
    return "/" + "/".join(parts)


def join_dos_path(directory: str, relative: str) -> str:
    relative = relative.replace("\\", "/").strip("/")
    base = normalize_dos_directory(directory)
    if not relative:
        return base
    return f"/{relative}" if base == "/" else f"{base}/{relative}"


def normalize_suffix(raw: str) -> str:
    text = raw.strip()
    if not text:
        return ""
    if not text.startswith("."):
        text = "." + text
    return text


def load_manifest(config_path: str | Path | None = None) -> dict[str, Any]:
    manifest = _read_json(DEFAULT_MANIFEST_PATH)
    if config_path is not None:
        overlay = _read_json(Path(config_path))
        for key in ("groups", "layout", "compile_c"):
            if key in overlay:
                if not isinstance(override := overlay[key], dict):
                    raise SystemExit(f"wdos build: '{key}' in {config_path} must be an object")
                manifest[key] = _deep_merge(manifest.get(key, {}), override)
        if "submodules" in overlay:
            manifest["submodules"] = overlay["submodules"]
        for key in ("enabled_submodules", "disabled_submodules"):
            if key in overlay:
                manifest[key] = overlay[key]
    validate_manifest(manifest)
    return manifest


def validate_manifest(manifest: dict[str, Any]) -> None:
    if manifest.get("version") != 1:
        raise SystemExit("wdos build: unsupported build manifest version")
    submodules = manifest.get("submodules")
    if not isinstance(submodules, list) or not submodules:
        raise SystemExit("wdos build: manifest must define a non-empty 'submodules' list")
    seen: set[str] = set()
    for module in submodules:
        if not isinstance(module, dict):
            raise SystemExit("wdos build: submodule entry must be an object")
        module_id = module.get("id")
        kind = module.get("kind")
        if not isinstance(module_id, str) or not module_id:
            raise SystemExit("wdos build: submodule is missing 'id'")
        if not isinstance(kind, str) or not kind:
            raise SystemExit(f"wdos build: submodule '{module_id}' is missing 'kind'")
        if module_id in seen:
            raise SystemExit(f"wdos build: duplicate submodule id '{module_id}'")
        seen.add(module_id)
        if "required" in module and not isinstance(module["required"], list):
            raise SystemExit(f"wdos build: submodule '{module_id}' field 'required' must be a list")
    for key in ("enabled_submodules", "disabled_submodules"):
        if key in manifest:
            value = manifest[key]
            if not isinstance(value, list) or any(not isinstance(item, str) for item in value):
                raise SystemExit(f"wdos build: '{key}' must be a list of strings")
            unknown = [item for item in value if item not in seen]
            if unknown:
                raise SystemExit(f"wdos build: '{key}' references unknown submodules: {', '.join(unknown)}")
    layout = manifest.get("layout")
    if layout is not None:
        if not isinstance(layout, dict):
            raise SystemExit("wdos build: manifest field 'layout' must be an object")
        for namespace, section in layout.items():
            if namespace == "default":
                entries = [("default", section)]
            else:
                if not isinstance(section, dict):
                    raise SystemExit(f"wdos build: layout namespace '{namespace}' must be an object")
                entries = list(section.items())
            for entry_name, entry in entries:
                if entry is None:
                    continue
                if not isinstance(entry, dict):
                    raise SystemExit(
                        f"wdos build: layout entry '{namespace}.{entry_name}' must be an object"
                    )
                for field in ("path", "suffix"):
                    value = entry.get(field)
                    if value is not None and not isinstance(value, str):
                        raise SystemExit(
                            f"wdos build: layout field '{namespace}.{entry_name}.{field}' "
                            "must be a string"
                        )
                strip_suffix = entry.get("strip_suffix")
                if strip_suffix is not None and not isinstance(strip_suffix, bool):
                    raise SystemExit(
                        f"wdos build: layout field '{namespace}.{entry_name}.strip_suffix' "
                        "must be a boolean"
                    )


def module_by_id(manifest: dict[str, Any], module_id: str) -> dict[str, Any]:
    for module in manifest["submodules"]:
        if module["id"] == module_id:
            return module
    raise SystemExit(f"wdos build: submodule '{module_id}' is not defined in manifest")


def select_submodules(manifest: dict[str, Any], *, skip_toolchain: bool = False) -> Selection:
    submodules = manifest["submodules"]
    enabled = manifest.get("enabled_submodules")
    enabled_set = set(enabled) if enabled is not None else None
    disabled_set = set(manifest.get("disabled_submodules", []))
    group_skips: dict[str, str] = {}
    for name, group in manifest.get("groups", {}).items():
        if name == "toolchain" and skip_toolchain:
            group_skips[name] = "--skip-toolchain"
            continue
        if not isinstance(group, dict):
            continue
        missing = [
            path for path in group.get("requires_paths", [])
            if not resolve_repo_path(path).exists()
        ]
        if missing:
            group_skips[name] = "missing " + ", ".join(missing)
    selected: list[dict[str, Any]] = []
    skipped: list[tuple[str, str]] = []
    for module in submodules:
        module_id = module["id"]
        if module.get("enabled", True) is False:
            skipped.append((module_id, "disabled in manifest"))
            continue
        if enabled_set is not None and module_id not in enabled_set:
            skipped.append((module_id, "not in enabled_submodules"))
            continue
        if module_id in disabled_set:
            skipped.append((module_id, "disabled_submodules"))
            continue
        group = module.get("group")
        if isinstance(group, str) and group in group_skips:
            skipped.append((module_id, f"group '{group}' skipped: {group_skips[group]}"))
            continue
        missing = [
            path for path in module.get("requires_paths", [])
            if not resolve_repo_path(path).exists()
        ]
        if missing:
            if module.get("optional", False):
                skipped.append((module_id, "missing " + ", ".join(missing)))
                continue
            raise SystemExit(
                f"wdos build: submodule '{module_id}' requires missing paths: {', '.join(missing)}"
            )
        selected.append(module)
    return Selection(selected=selected, skipped=skipped, group_skips=group_skips)


def _add_missing(missing: list[str], raw: str) -> None:
    if raw not in missing:
        missing.append(raw)


def validate_module_files(module: dict[str, Any]) -> None:
    module_id = module["id"]
    missing: list[str] = []
    candidates: list[str] = []

    for raw in module.get("required", []):
        candidates.append(raw)
    for field in ("c_sources", "asm_sources", "host_sources", "guest_sources", "bootstrap_sources"):
        for raw in module.get(field, []):
            candidates.append(raw)
    for entry in module.get("sources", []):
        if isinstance(entry, str):
            candidates.append(entry)
        elif isinstance(entry, dict):
            path = entry.get("path")
            fallback = entry.get("fallback")
            if fallback:
                if not (
                    (path and resolve_repo_path(path).is_file())
                    or resolve_repo_path(fallback).is_file()
                ):
                    _add_missing(missing, f"{path} (or fallback {fallback})")
            elif path:
                candidates.append(path)
    for entry in module.get("platform_sources", []):
        if entry.get("source"):
            candidates.append(entry["source"])
    for entry in module.get("outputs", []):
        if entry.get("source"):
            candidates.append(entry["source"])
    for key in ("main_source", "linker_script", "crt0"):
        value = module.get(key)
        if isinstance(value, str):
            candidates.append(value)
        elif isinstance(value, dict) and value.get("source"):
            candidates.append(value["source"])
    if isinstance(module.get("libc_core"), dict) and module["libc_core"].get("source"):
        candidates.append(module["libc_core"]["source"])
    for entry in module.get("install_files", []):
        path = entry.get("source")
        if path and not entry.get("optional", False):
            candidates.append(path)
    for entry in module.get("extra_installs", []):
        if entry.get("source"):
            candidates.append(entry["source"])

    for raw in candidates:
        if not resolve_repo_path(raw).is_file():
            _add_missing(missing, raw)

    for key in ("source_dir", "source"):
        value = module.get(key)
        if isinstance(value, str) and not resolve_repo_path(value).exists():
            _add_missing(missing, value)
    for entry in module.get("include_trees", []):
        source = entry.get("source")
        if source and not resolve_repo_path(source).exists():
            _add_missing(missing, source)
    for raw in module.get("requires_paths", []):
        if not resolve_repo_path(raw).exists():
            _add_missing(missing, raw)

    if missing:
        lines = "\n".join(f"  - {item}" for item in missing)
        raise SystemExit(
            f"wdos build: submodule '{module_id}' is missing required files:\n{lines}"
        )


def _pick_field(layers: list[Any], key: str) -> str:
    for layer in layers:
        if not isinstance(layer, dict):
            continue
        value = layer.get(key)
        if value is None or value == "":
            continue
        if not isinstance(value, str):
            raise SystemExit(f"wdos build: layout field '{key}' must be a string")
        return value
    return ""


def _pick_flag(layers: list[Any], key: str) -> bool:
    for layer in layers:
        if not isinstance(layer, dict):
            continue
        value = layer.get(key)
        if value is None:
            continue
        if not isinstance(value, bool):
            raise SystemExit(f"wdos build: layout field '{key}' must be a boolean")
        return value
    return False


def resolve_layout(
    manifest: dict[str, Any],
    artifact_id: str,
    *,
    namespace: str = "artifacts",
    default_path: str = "/",
    default_suffix: str = ".img",
) -> ResolvedLayout:
    layout = manifest.get("layout", {})
    if not isinstance(layout, dict):
        raise SystemExit("wdos build: manifest field 'layout' must be an object")
    section = layout.get(namespace, {})
    if not isinstance(section, dict):
        raise SystemExit(f"wdos build: layout namespace '{namespace}' must be an object")
    default_layer = layout.get("default", {})
    if not isinstance(default_layer, dict):
        raise SystemExit("wdos build: layout.default must be an object")
    layers = [section.get(artifact_id), section.get("*"), default_layer]
    raw_path = _pick_field(layers, "path")
    raw_suffix = _pick_field(layers, "suffix")
    directory = normalize_dos_directory(raw_path) if raw_path else normalize_dos_directory(default_path)
    if _pick_flag(layers, "strip_suffix"):
        suffix = ""
    else:
        suffix = normalize_suffix(raw_suffix) if raw_suffix else normalize_suffix(default_suffix)
    return ResolvedLayout(directory=directory, suffix=suffix)


def resolve_file_layout(manifest: dict[str, Any], dos_path: str) -> str:
    normalized = normalize_dos_directory(dos_path)
    if normalized == "/":
        return normalized
    directory, separator, name = normalized.rpartition("/")
    if not separator:
        directory = "/"
    dot = name.rfind(".")
    if dot > 0:
        stem = name[:dot]
        suffix = name[dot:]
    else:
        stem = name
        suffix = ""
    layout = resolve_layout(
        manifest,
        normalized,
        namespace="files",
        default_path=directory or "/",
        default_suffix=suffix,
    )
    return layout.dos_path(stem)
