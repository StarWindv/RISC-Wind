"""Verify the manifest-driven wdos build config and installed-file layout overrides."""
import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys


def run(command, cwd=None, env=None):
    result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            f"command failed ({result.returncode}): {' '.join(map(str, command))}\n"
            f"{result.stdout}\n{result.stderr}"
        )
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--clang", required=True)
    parser.add_argument("--windllc", required=True)
    parser.add_argument("--windasm", required=True)
    parser.add_argument("--windld", required=True)
    parser.add_argument("--wdos-mkimage", required=True)
    parser.add_argument("--wdos-get", required=True)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "wdos_build_config_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    sys.path.insert(0, str(root / "Examples" / "wdos"))
    from wdos_build.manifest import (
        load_manifest,
        resolve_file_layout,
        resolve_layout,
        select_submodules,
        validate_module_files,
    )

    default_manifest = load_manifest()
    default_selection = select_submodules(default_manifest, skip_toolchain=True)
    default_ids = [module["id"] for module in default_selection.selected]
    if default_ids != ["kernel", "firmware", "programs"]:
        raise RuntimeError(f"unexpected default skip-toolchain selection: {default_ids}")
    for module in default_selection.selected:
        validate_module_files(module)

    expected_defaults = [
        ("hello", "programs", "/", ".img", "/hello.img"),
        ("lua", "artifacts", "/", ".img", "/lua.img"),
        ("qjs", "artifacts", "/", ".img", "/qjs.img"),
        ("wdos_picolibc", "artifacts", "/picolibc", ".rwo", "/picolibc/wdos_picolibc.rwo"),
        ("libc", "artifacts", "/picolibc", ".a", "/picolibc/libc.a"),
    ]
    for artifact_id, namespace, default_path, default_suffix, expected in expected_defaults:
        layout = resolve_layout(
            default_manifest,
            artifact_id,
            namespace=namespace,
            default_path=default_path,
            default_suffix=default_suffix,
        )
        if layout.dos_path(artifact_id) != expected:
            raise RuntimeError(
                f"default layout for {artifact_id}: {layout.dos_path(artifact_id)} != {expected}"
            )
    if resolve_file_layout(default_manifest, "/app.ld") != "/app.ld":
        raise RuntimeError("default static file layout changed unexpectedly")

    config_path = work / "config.json"
    config_path.write_text(
        json.dumps(
            {
                "enabled_submodules": ["kernel", "firmware", "programs"],
                "layout": {
                    "programs": {
                        "*": {"path": "/bin"},
                        "hello": {"suffix": "wd"},
                        "status": {"path": "/tools", "suffix": ""},
                    },
                    "artifacts": {
                        "lua": {"path": "/lang", "suffix": ".bin"},
                        "qjs": {"path": "/js", "suffix": ""},
                        "wdos_picolibc": {"path": "", "suffix": ""},
                        "tree": {"path": "/bin", "strip_suffix": True},
                    },
                    "files": {
                        "/app.ld": {"path": "/script"},
                        "/m2.ld": {"path": "/script", "suffix": ".ld"},
                    },
                },
            },
            indent=2,
        ),
        encoding="utf-8",
    )
    custom_manifest = load_manifest(config_path)
    custom_selection = select_submodules(custom_manifest)
    custom_ids = [module["id"] for module in custom_selection.selected]
    if custom_ids != ["kernel", "firmware", "programs"]:
        raise RuntimeError(f"custom enabled_submodules not honored: {custom_ids}")
    for module in custom_selection.selected:
        validate_module_files(module)

    custom_layouts = [
        ("hello", "programs", "/", ".img", "/bin/hello.wd"),
        ("status", "programs", "/", ".img", "/tools/status.img"),
        ("fault", "programs", "/", ".img", "/bin/fault.img"),
        ("lua", "artifacts", "/", ".img", "/lang/lua.bin"),
        ("qjs", "artifacts", "/", ".img", "/js/qjs.img"),
        ("wdos_picolibc", "artifacts", "/picolibc", ".rwo", "/picolibc/wdos_picolibc.rwo"),
        ("libc", "artifacts", "/picolibc", ".a", "/picolibc/libc.a"),
    ]
    for artifact_id, namespace, default_path, default_suffix, expected in custom_layouts:
        layout = resolve_layout(
            custom_manifest,
            artifact_id,
            namespace=namespace,
            default_path=default_path,
            default_suffix=default_suffix,
        )
        if layout.dos_path(artifact_id) != expected:
            raise RuntimeError(
                f"custom layout for {artifact_id}: {layout.dos_path(artifact_id)} != {expected}"
            )
    stripped = resolve_layout(custom_manifest, "tree", default_suffix=".img")
    if stripped.suffix != "" or stripped.dos_path("tree") != "/bin/tree":
        raise RuntimeError(f"strip_suffix not honored: {stripped}")
    expected_file_layouts = {
        "/app.ld": "/script/app.ld",
        "/m2.ld": "/script/m2.ld",
        "/picolibc/wdos_picolibc.ld": "/picolibc/wdos_picolibc.ld",
    }
    for original, expected in expected_file_layouts.items():
        actual = resolve_file_layout(custom_manifest, original)
        if actual != expected:
            raise RuntimeError(f"custom file layout for {original}: {actual} != {expected}")

    disabled_path = work / "disabled.json"
    disabled_path.write_text(
        json.dumps({"disabled_submodules": ["tree", "quickjs"]}),
        encoding="utf-8",
    )
    disabled_manifest = load_manifest(disabled_path)
    disabled_ids = [module["id"] for module in select_submodules(disabled_manifest).selected]
    if "tree" in disabled_ids or "quickjs" in disabled_ids:
        raise RuntimeError(f"disabled_submodules not honored: {disabled_ids}")

    environment = dict(os.environ)
    environment.update({
        "WIND_CLANG": arguments.clang,
        "WIND_LLVM_WINDLLC": arguments.windllc,
        "WIND_WINDASM": arguments.windasm,
        "WIND_WINDLD": arguments.windld,
        "WDOS_MKIMAGE": arguments.wdos_mkimage,
    })
    build_out = work / "build"
    run(
        [
            sys.executable,
            str(root / "Examples" / "wdos" / "build.py"),
            "--out", str(build_out),
            "--volume-blocks", "4096",
            "--config", str(config_path),
        ],
        cwd=root,
        env=environment,
    )

    hello_image = build_out / "hello.wd"
    status_image = build_out / "status.img"
    fault_image = build_out / "fault.img"
    for path in (hello_image, status_image, fault_image):
        if not path.is_file():
            raise RuntimeError(f"custom build did not produce {path}")
    if (build_out / "hello.img").exists():
        raise RuntimeError("custom build still produced default hello.img")

    ssd = build_out / "run" / "ssd.img"
    expected_files = [
        ("/bin/hello.wd", hello_image),
        ("/tools/status.img", status_image),
        ("/bin/fault.img", fault_image),
    ]
    for dos_path, host_path in expected_files:
        extracted = work / ("extracted_" + host_path.name)
        run([arguments.wdos_get, str(ssd), dos_path, str(extracted)], cwd=root)
        if extracted.read_bytes() != host_path.read_bytes():
            raise RuntimeError(f"extracted {dos_path} does not match {host_path}")

    missing = subprocess.run(
        [arguments.wdos_get, str(ssd), "/hello.img", str(work / "missing.img")],
        cwd=root,
        capture_output=True,
        text=True,
    )
    if missing.returncode == 0:
        raise RuntimeError("custom image unexpectedly contains /hello.img")

    print("wdos build config test passed")


if __name__ == "__main__":
    main()
