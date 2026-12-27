"""Core compiler/linker/picolibc/image services for wdos builds."""
from __future__ import annotations

import os
import shutil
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
        self.clang = runner.find_tool("WIND_CLANG", ["clang"], [])
        self.windllc = runner.find_tool(
            "WIND_LLVM_WINDLLC",
            ["windllc-llvm"],
            [paths.ROOT / "Compiler" / "llvm" / "build" / "windllc-llvm.exe"],
        )
        self.windasm = runner.find_tool(
            "WIND_WINDASM", ["windasm"], [paths.ROOT / "build" / "windasm.exe"]
        )
        self.windld = runner.find_tool(
            "WIND_WINDLD", ["windld"], [paths.ROOT / "build" / "windld.exe"]
        )
        self.mkimage = runner.find_tool(
            "WDOS_MKIMAGE", ["wdos_mkimage"], [paths.ROOT / "build" / "wdos_mkimage.exe"]
        )
        self.emulator = str(paths.ROOT / "build" / "emulator.exe")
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

    def meson_environment(self) -> dict[str, str]:
        env = os.environ.copy()
        env.update({
            "WIND_CLANG": self.clang,
            "WIND_LLVM_WINDLLC": self.windllc,
            "WIND_WINDASM": self.windasm,
            "WIND_WINDLD": self.windld,
            "WIND_PICOLIBC_BUILD": str(self.picolibc_build),
        })
        if self.clang_resource_dir:
            env["WIND_CLANG_RESOURCE_DIR"] = self.clang_resource_dir
        return env

    def picolibc_config(self) -> dict:
        return module_by_id(self.manifest, "picolibc")

    def ensure_picolibc_build(self) -> Path:
        if self._picolibc_ready:
            return self.picolibc_build
        libc_archive = self.picolibc_build / "libc.a"
        fallback_archive = self.picolibc_build / "libos" / "fallback" / "libos-fallback.a"
        if libc_archive.exists() and fallback_archive.exists():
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
        if not (self.picolibc_build / "build.ninja").exists():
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
        if not libc_archive.exists() or not fallback_archive.exists():
            raise SystemExit("wdos build: picolibc build did not produce expected archives")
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
