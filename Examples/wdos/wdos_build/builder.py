"""Core compiler/linker/picolibc/image services for wdos builds."""
# SPDX-License-Identifier: Apache-2.0
# Modified for POSIX/macOS host support (2026); see NOTICE.
from __future__ import annotations

import os
import shlex
import shutil
import stat
import subprocess
import sys
from pathlib import Path

from . import paths, runner
from .manifest import load_manifest, module_by_id, resolve_file_layout, resolve_layout
from .model import InstallSpec
from .paths import resolve_repo_path


class Builder:
    def __init__(
        self,
        out_dir: Path,
        volume_blocks: int,
        memory_size: int,
        *,
        manifest: dict | None = None,
    ) -> None:
        self.manifest = manifest if manifest is not None else load_manifest()
        self.out_dir = Path(out_dir)
        self.nic_options: list[str] = []
        self.obj_dir = self.out_dir / "obj"
        self.toolchain_dir = self.obj_dir / "toolchain"
        self.stage_dir = self.out_dir / "stage"
        self.toolchain_dir.mkdir(parents=True, exist_ok=True)
        self.stage_dir.mkdir(parents=True, exist_ok=True)
        self.volume_blocks = volume_blocks
        self.memory_size = memory_size
        exe_suffix = ".exe" if os.name == "nt" else ""
        build_dirs: list[Path] = []
        for env_key in ("WIND_EMULATOR", "WIND_WINDASM", "WIND_WINDLD", "WDOS_MKIMAGE"):
            val = os.environ.get(env_key)
            if val:
                parent = Path(val).resolve().parent
                if parent not in build_dirs:
                    build_dirs.append(parent)
        for default_dir in (paths.ROOT / "build", paths.ROOT / "build-release"):
            if default_dir not in build_dirs:
                build_dirs.append(default_dir)

        def _bin_candidates(name: str) -> list[Path]:
            out: list[Path] = []
            for d in build_dirs:
                out.append(d / f"{name}{exe_suffix}")
                out.append(d / name)
                out.append(d / f"{name}.exe")
            return out

        self.windllc = runner.find_tool(
            "WIND_LLVM_WINDLLC",
            ["windllc-llvm"],
            [
                paths.ROOT / "Compiler" / "llvm" / "build" / f"windllc-llvm{exe_suffix}",
                paths.ROOT / "Compiler" / "llvm" / "build" / "windllc-llvm",
                paths.ROOT / "Compiler" / "llvm" / "build" / "windllc-llvm.exe",
            ],
        )

        # Prefer the LLVM version matching windllc-llvm so newer Apple Clang IR
        # (e.g. LLVM 21's `range(i32 ...)` attribute) does not fail LLVM 18 parsing.
        clang_candidates: list[Path] = []
        windllc_sibling_clang = Path(self.windllc).resolve().parent / f"clang{exe_suffix}"
        clang_candidates.append(windllc_sibling_clang)
        for env_key in ("LLVM_ROOT", "LLVM_HOME"):
            val = os.environ.get(env_key)
            if val:
                clang_candidates.append(Path(val) / "bin" / f"clang{exe_suffix}")
        for brew_prefix in ("/opt/homebrew/opt/llvm@18", "/usr/local/opt/llvm@18", "/opt/homebrew/opt/llvm"):
            clang_candidates.append(Path(brew_prefix) / "bin" / "clang")

        if os.environ.get("WIND_CLANG"):
            self.clang = os.environ["WIND_CLANG"]
        else:
            matched_clang = next((str(p) for p in clang_candidates if p.exists()), None)
            self.clang = matched_clang or runner.find_tool("WIND_CLANG", ["clang"], [])
        self.windasm = runner.find_tool("WIND_WINDASM", ["windasm"], _bin_candidates("windasm"))
        self.windld = runner.find_tool("WIND_WINDLD", ["windld"], _bin_candidates("windld"))
        self.mkimage = runner.find_tool("WDOS_MKIMAGE", ["wdos_mkimage"], _bin_candidates("wdos_mkimage"))
        emulator_override = os.environ.get("WIND_EMULATOR")
        if emulator_override:
            self.emulator = emulator_override
        else:
            for candidate in _bin_candidates("emulator"):
                if candidate.exists():
                    self.emulator = str(candidate)
                    break
            else:
                self.emulator = str(build_dirs[0] / f"emulator{exe_suffix}")
        self.clang_resource_dir = os.environ.get("WIND_CLANG_RESOURCE_DIR", "")
        self.picolibc_build = Path(
            os.environ.get("WIND_PICOLIBC_BUILD", str(paths.DEFAULT_PICOLIBC_BUILD))
        ).resolve()
        self._picolibc_platform_built: list[tuple[dict, Path]] | None = None
        self._picolibc_ready = False
        self._meson_command: list[str] | None = None

    def compile_c(self, source: Path, output: Path, extra_llc: list[str] | None = None) -> None:
        stem = output.stem
        ll_path = self.obj_dir / f"{stem}.ll"
        asm_path = self.obj_dir / f"{stem}.s"
        command = [
            self.clang,
            "--target=riscv64-unknown-elf",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-O2",
            "-S",
            "-emit-llvm",
        ]
        if self.clang_resource_dir:
            command.extend(["-resource-dir", self.clang_resource_dir])
        for directory in self.manifest.get("compile_c", {}).get("include_dirs", []):
            command.extend(["-I", str(resolve_repo_path(directory))])
        command.extend([str(source), "-o", str(ll_path)])
        runner.run(command)
        llc_command = [self.windllc, str(ll_path), "-o", str(asm_path)]
        if extra_llc:
            llc_command.extend(extra_llc)
        runner.run(llc_command)
        runner.run([self.windasm, "-c", str(asm_path), "-o", str(output)])

    def compile_wind_c(
        self,
        source: Path,
        output: Path,
        extra_flags: list[str] | None = None,
    ) -> None:
        self.ensure_picolibc_build()
        stem = output.stem
        ll_path = self.toolchain_dir / f"{stem}.ll"
        asm_path = self.toolchain_dir / f"{stem}.s"
        command = [
            self.clang,
            "--target=riscv64-unknown-elf",
            "-D__wind__=1",
            "-D__WIND__=1",
            "-U__SIZEOF_INT128__",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-D_FILE_OFFSET_BITS=64",
            "-O2",
            "-S",
            "-emit-llvm",
        ]
        if self.clang_resource_dir:
            command.extend(["-resource-dir", self.clang_resource_dir])
        command.extend([
            "-I", str(paths.ROOT),
            "-I", str(paths.WDOS_DIR / "include"),
            "-I", str(self.picolibc_build),
            "-I", str(paths.PICOLIBC_DIR / "libc" / "include"),
        ])
        if extra_flags:
            command.extend(extra_flags)
        command.extend([str(source), "-o", str(ll_path)])
        runner.run(command)
        runner.run([self.windllc, str(ll_path), "-o", str(asm_path)])
        runner.run([self.windasm, "-c", str(asm_path), "-o", str(output)])

    def assemble(self, source: Path, output: Path) -> None:
        runner.run([self.windasm, "-c", str(source), "-o", str(output)])

    def _command_works(self, command: list[str], *extra: str) -> bool:
        return runner.command_works(command, *extra)

    def find_meson_command(self) -> list[str] | None:
        if self._meson_command is not None:
            return self._meson_command
        override = os.environ.get("WIND_MESON")
        if override:
            self._meson_command = [override]
            return self._meson_command
        for name in ["meson", "meson.exe"]:
            found = shutil.which(name)
            if found and self._command_works([found], "--version"):
                self._meson_command = [found]
                return self._meson_command
        for candidate in [
            paths.ROOT / ".temp" / "meson-venv" / "Scripts" / "meson.exe",
            paths.ROOT / ".temp" / "meson-venv" / "bin" / "meson",
        ]:
            if candidate.exists() and self._command_works([str(candidate)], "--version"):
                self._meson_command = [str(candidate)]
                return self._meson_command
        python_candidates: list[str] = []
        for value in [os.environ.get("WIND_MESON_PYTHON"), sys.executable]:
            if value:
                python_candidates.append(value)
        for name in ["python", "python3"]:
            found = shutil.which(name)
            if found:
                python_candidates.append(found)
        for path in [
            paths.ROOT / ".temp" / "meson-venv" / "Scripts" / "python.exe",
            paths.ROOT / ".temp" / "meson-venv" / "bin" / "python",
        ]:
            if path.exists():
                python_candidates.append(str(path))
        for python in python_candidates:
            command = [python, "-m", "mesonbuild.mesonmain"]
            if self._command_works(command, "--version"):
                self._meson_command = command
                return self._meson_command
        return None

    def ensure_meson_command(self) -> list[str] | None:
        command = self.find_meson_command()
        if command is not None:
            return command
        venv_dir = paths.ROOT / ".temp" / "meson-venv"
        venv_dir.parent.mkdir(parents=True, exist_ok=True)
        print(f"wdos build: meson not found; preparing {venv_dir} ...")
        if not venv_dir.exists():
            result = subprocess.run([sys.executable, "-m", "venv", str(venv_dir)], cwd=paths.ROOT)
            if result.returncode != 0:
                return None
        venv_python = venv_dir / ("Scripts" if os.name == "nt" else "bin") / (
            "python.exe" if os.name == "nt" else "python"
        )
        module_command = [str(venv_python), "-m", "mesonbuild.mesonmain"]
        if not self._command_works(module_command, "--version"):
            result = subprocess.run(
                [
                    str(venv_python),
                    "-m",
                    "pip",
                    "install",
                    "--disable-pip-version-check",
                    "meson",
                ],
                cwd=paths.ROOT,
            )
            if result.returncode != 0:
                return None
        if self._command_works(module_command, "--version"):
            self._meson_command = module_command
            return self._meson_command
        return None

    def _find_llvm_ar(self) -> str | None:
        override = os.environ.get("WIND_AR")
        if override:
            return override
        candidates: list[Path] = []
        for env_key in ("LLVM_ROOT", "LLVM_HOME"):
            val = os.environ.get(env_key)
            if val:
                candidates.append(Path(val) / "bin" / ("llvm-ar.exe" if os.name == "nt" else "llvm-ar"))
        for prefix in ("/opt/homebrew/opt/llvm@18", "/usr/local/opt/llvm@18", "/opt/homebrew/opt/llvm"):
            candidates.append(Path(prefix) / "bin" / "llvm-ar")
        windllc_sibling = Path(self.windllc).resolve().parent / ("llvm-ar.exe" if os.name == "nt" else "llvm-ar")
        candidates.insert(0, windllc_sibling)
        for cand in candidates:
            if cand.exists():
                return str(cand)
        return shutil.which("llvm-ar")

    def _prepare_picolibc_shims(self) -> Path | None:
        if os.name == "nt":
            return None
        llvm_ar = self._find_llvm_ar()
        if not llvm_ar:
            return None
        shim_dir = paths.ROOT / ".temp" / "picolibc-shims"
        shim_dir.mkdir(parents=True, exist_ok=True)

        def _write_exec(name: str, script: str) -> None:
            target = shim_dir / name
            if not target.exists() or target.read_text(encoding="utf-8") != script:
                target.write_text(script, encoding="utf-8")
            target.chmod(target.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

        quoted_ar = shlex.quote(llvm_ar)
        _write_exec("llvm-ar", f"#!/bin/sh\nexec {quoted_ar} \"$@\"\n")
        _write_exec("ar", f"#!/bin/sh\nexec {quoted_ar} \"$@\"\n")
        _write_exec("ranlib", "#!/bin/sh\nexit 0\n")
        _write_exec("python", f"#!/bin/sh\nexec {shlex.quote(sys.executable)} \"$@\"\n")
        return shim_dir

    def meson_environment(self) -> dict[str, str]:
        env = os.environ.copy()
        env.update({
            "WIND_ROOT": str(paths.ROOT),
            "WIND_CLANG": self.clang,
            "WIND_LLVM_WINDLLC": self.windllc,
            "WIND_WINDASM": self.windasm,
            "WIND_WINDLD": self.windld,
            "WIND_PICOLIBC_BUILD": str(self.picolibc_build),
        })
        if self.clang_resource_dir:
            env["WIND_CLANG_RESOURCE_DIR"] = self.clang_resource_dir
        shim_dir = self._prepare_picolibc_shims()
        if shim_dir is not None:
            llvm_ar = shim_dir / "llvm-ar"
            env["WIND_AR"] = str(llvm_ar)
            existing_path = env.get("PATH", "")
            env["PATH"] = f"{shim_dir}{os.pathsep}{existing_path}" if existing_path else str(shim_dir)
        return env

    def picolibc_config(self) -> dict:
        return module_by_id(self.manifest, "picolibc")

    @staticmethod
    def _archive_nonempty(path: Path, min_bytes: int = 512) -> bool:
        return path.is_file() and path.stat().st_size >= min_bytes

    def ensure_picolibc_build(self) -> Path:
        if self._picolibc_ready:
            return self.picolibc_build
        libc_archive = self.picolibc_build / "libc.a"
        fallback_archive = self.picolibc_build / "libos" / "fallback" / "libos-fallback.a"
        if self._archive_nonempty(libc_archive, 1024) and self._archive_nonempty(fallback_archive, 256):
            self._picolibc_ready = True
            return self.picolibc_build
        if not paths.PICOLIBC_DIR.exists():
            raise SystemExit(
                "wdos build: .repos/picolibc is missing; picolibc is required for the guest toolchain"
            )
        meson = self.ensure_meson_command()
        if meson is None:
            raise SystemExit(
                "wdos build: cannot find meson to build picolibc "
                "(install Meson/Ninja or set WIND_MESON / WIND_MESON_PYTHON)"
            )
        env = self.meson_environment()
        build_ninja = self.picolibc_build / "build.ninja"
        if build_ninja.exists():
            ninja_text = build_ninja.read_text(encoding="utf-8", errors="ignore")
            # On macOS, Apple ar/ranlib silently strip non-Mach-O RWINDOBJ members;
            # force a fresh meson setup if the existing ninja file invokes system ranlib.
            if "&& ranlib " in ninja_text or (os.name != "nt" and "picolibc-shims" not in ninja_text):
                shutil.rmtree(self.picolibc_build)
        if not build_ninja.exists():
            setup = [
                *meson,
                "setup",
                str(self.picolibc_build),
                str(paths.PICOLIBC_DIR),
                "--cross-file", str(paths.PICOLIBC_DIR / "scripts" / "cross-wind.txt"),
                *self.picolibc_config().get("meson_options", []),
            ]
            runner.run(setup, cwd=paths.ROOT, env=env)
        runner.run([*meson, "compile", "-C", str(self.picolibc_build)], cwd=paths.ROOT, env=env)
        if not self._archive_nonempty(libc_archive, 1024) or not self._archive_nonempty(fallback_archive, 256):
            raise SystemExit("wdos build: picolibc build produced empty or missing static archives")
        self._picolibc_ready = True
        return self.picolibc_build

    def build_picolibc_platform_entries(self) -> list[tuple[dict, Path]]:
        if self._picolibc_platform_built is not None:
            return self._picolibc_platform_built
        self.ensure_picolibc_build()
        built: list[tuple[dict, Path]] = []
        for entry in self.picolibc_config().get("platform_sources", []):
            source = resolve_repo_path(entry["source"])
            artifact = entry.get("artifact", source.stem)
            output = self.toolchain_dir / f"{artifact}.rwo"
            if source.suffix.lower() == ".asm":
                self.assemble(source, output)
            else:
                self.compile_wind_c(source, output, entry.get("flags"))
            built.append((entry, output))
        self._picolibc_platform_built = built
        return built

    def build_picolibc_platform(self) -> list[Path]:
        return [path for _, path in self.build_picolibc_platform_entries()]

    def link_picolibc_image(
        self,
        image: Path,
        objects: list[Path],
        linker_script: Path | None = None,
    ) -> None:
        build = self.ensure_picolibc_build()
        platform = self.build_picolibc_platform()
        script = linker_script or (paths.LIBC_DIR / "wdos_picolibc.ld")
        runner.run([
            self.windld,
            "-T", str(script),
            "-o", str(image),
            "-e", "_start",
            *[str(item) for item in objects],
            *[str(item) for item in platform],
            str(build / "libc.a"),
            str(build / "libos" / "fallback" / "libos-fallback.a"),
        ])

    def stage_text(self, source: Path, dos_path: str) -> tuple[Path, str]:
        parts = [part for part in dos_path.split("/") if part]
        target = self.stage_dir.joinpath(*parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(runner.normalize_lines(source.read_bytes()))
        return target, dos_path

    def make_static_install(self, source: Path, dos_path: str) -> InstallSpec:
        staged, target = self.stage_text(source, dos_path)
        return InstallSpec(host_path=staged, dos_path=target)

    def make_install_spec(
        self,
        host_path: Path,
        artifact_id: str,
        stem: str,
        *,
        namespace: str = "artifacts",
        default_path: str = "/",
        default_suffix: str = ".img",
    ) -> InstallSpec:
        return InstallSpec(
            host_path=host_path,
            artifact_id=artifact_id,
            stem=stem,
            namespace=namespace,
            default_path=default_path,
            default_suffix=default_suffix,
        )

    def resolve_layout(
        self,
        artifact_id: str,
        *,
        namespace: str = "artifacts",
        default_path: str = "/",
        default_suffix: str = ".img",
    ):
        return resolve_layout(
            self.manifest,
            artifact_id,
            namespace=namespace,
            default_path=default_path,
            default_suffix=default_suffix,
        )

    def image_output_path(
        self,
        artifact_id: str,
        stem: str,
        *,
        namespace: str = "artifacts",
        default_path: str = "/",
        default_suffix: str = ".img",
    ) -> Path:
        layout = self.resolve_layout(
            artifact_id,
            namespace=namespace,
            default_path=default_path,
            default_suffix=default_suffix,
        )
        return self.out_dir / f"{stem}{layout.suffix}"

    def resolve_install_dos_path(self, spec: InstallSpec) -> str:
        if spec.dos_path is not None:
            dos_path = spec.dos_path
            if not dos_path.startswith("/"):
                dos_path = "/" + dos_path
            return resolve_file_layout(self.manifest, dos_path)
        if spec.artifact_id is None or spec.stem is None:
            raise SystemExit("wdos build: install spec is missing artifact id or stem")
        layout = self.resolve_layout(
            spec.artifact_id,
            namespace=spec.namespace,
            default_path=spec.default_path,
            default_suffix=spec.default_suffix,
        )
        return layout.dos_path(spec.stem)

    def create_image(
        self,
        kernel: Path,
        bootloader: Path,
        keyboard: Path,
        installs: list[InstallSpec],
        *,
        volume_label: str = "wdos",
    ) -> tuple[Path, Path]:
        run_dir = self.out_dir / "run"
        command = [
            self.mkimage,
            "-o", str(run_dir),
            "--dos", str(kernel.resolve()),
            "--bootloader", str(bootloader.resolve()),
            "--keyboard", str(keyboard.resolve()),
            "--memory-size", hex(self.memory_size),
            "--volume-blocks", str(self.volume_blocks),
            "--volume-label", volume_label,
        ]
        seen: dict[str, Path] = {}
        for spec in installs:
            host = Path(spec.host_path)
            if not host.is_file():
                raise SystemExit(f"wdos build: installed file is missing: {host}")
            dos_path = self.resolve_install_dos_path(spec)
            if dos_path in seen:
                raise SystemExit(
                    f"wdos build: duplicate installed path {dos_path} "
                    f"({seen[dos_path]} and {host})"
                )
            seen[dos_path] = host
            command.extend(["--file", str(host), dos_path])
        command.extend(self.nic_options)
        runner.run(command)
        return run_dir / "config.bin", run_dir / "ssd.img"

    def build_lua(self) -> Path:
        from . import submodules

        module = module_by_id(self.manifest, "lua")
        result = submodules.build_module(self, module)
        image = result.host.get("lua")
        if image is None:
            raise SystemExit("wdos build: lua submodule did not produce an image")
        return image
