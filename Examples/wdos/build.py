#!/usr/bin/env python3
"""Build the wdos kernel, sample programs, guest toolchain and a bootable SSD image.

Usage:
    python Examples/wdos/build.py [--out DIR] [--volume-blocks N] [--memory-size N] [--run]

The output directory receives wdos.img, hello.img, pico_hello.img, m2.img,
windasm.img, windld.img, bootloader.img, keyboard_firmware.img and
run/{config.bin,ssd.img}.  The run directory can be started with:

    build/emulator.exe <out>/run/config.bin --disk <out>/run/ssd.img

When .repos/M2-Planet and .repos/picolibc are present, the guest toolchain is
built and staged into the ext2 volume as well:

    /m2.img, /windasm.img, /windld.img   guest compiler/assembler/linker
    /cproc.img, /qbe.img                guest CProc compiler and QBE code generator
    /m2.ld, /app.ld                     linker scripts
    /libc-core.rwo                      M2-Planet runtime (M2libc)
    /m2_crt0.rwo, /m2_crt0.asm          minimal M2 startup without M2libc
    /m2libc/                            M2libc headers and sources
    /picolibc/                          Wind ABI libc.a, fallback runtime,
                                        wdos picolibc startup layer and headers
    /cproc/include/                     compiler-provided C headers for CProc
    /lua.img, /lua_test.lua             Lua interpreter (when .repos/lua exists)
    /qjs.img, /qjs_test.js              QuickJS interpreter (when .repos/quickjs exists)
    /examples/hello.c, /examples/tiny.c sample programs for the in-DOS loop
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

import build_network

WDOS_DIR = Path(__file__).resolve().parent
ROOT = WDOS_DIR.parents[1]
KERNEL_DIR = WDOS_DIR / "kernel"
RUNTIME_DIR = WDOS_DIR / "runtime"
PROGRAMS_DIR = WDOS_DIR / "programs"
LIBC_DIR = WDOS_DIR / "libc"
EXAMPLES_DIR = WDOS_DIR / "examples"
FS_DIR = ROOT / "Firmware" / "FileSystem"
DISK_DIR = ROOT / "Firmware" / "Disk"
KBD_DIR = ROOT / "Firmware" / "Keyboard"
BOOT_DIR = ROOT / "Firmware" / "BootLoader"
LIB_DIR = ROOT / "Lib"

M2_DIR = ROOT / ".repos" / "M2-Planet"
if not M2_DIR.exists():
    fallback_m2 = ROOT / ".repos" / "m2-planet"
    if fallback_m2.exists():
        M2_DIR = fallback_m2
M2LIBC_DIR = M2_DIR / "M2libc"
PICOLIBC_DIR = ROOT / ".repos" / "picolibc"
DEFAULT_PICOLIBC_BUILD = ROOT / ".temp" / "picolibc-wind-build"
CPROC_INCLUDE_DIR = WDOS_DIR / "include" / "cproc"
QBE_DIR = ROOT / ".repos" / "QBE" / "QBE"
CPROC_DIR = ROOT / ".repos" / "QBE" / "CProc"
LUA_DIR = ROOT / ".repos" / "lua"
LUA_PORT_DIR = WDOS_DIR / "lua"
QUICKJS_DIR = ROOT / ".repos" / "quickjs"
QUICKJS_PORT_DIR = WDOS_DIR / "quickjs"
TREE_PORT_DIR = WDOS_DIR / "tree"

KERNEL_STACK_TOP = 0x500000
MEMORY_SIZE = 0x4000000
DEFAULT_VOLUME_BLOCKS = 16384

EXT2_SOURCES = [
    "ext2_cache.c",
    "ext2_super.c",
    "ext2_inode.c",
    "ext2_file.c",
    "ext2_dir.c",
    "ext2_format.c",
    "ext2_resize.c",
    "ext2_check.c",
]

M2_SOURCES = [
    "cc.c",
    "cc_reader.c",
    "cc_strings.c",
    "cc_types.c",
    "cc_emit.c",
    "cc_core.c",
    "cc_macro.c",
    "cc_globals.c",
]

HOST_M2_SOURCES = [
    "M2libc/bootstrappable.c",
    "cc_reader.c",
    "cc_strings.c",
    "cc_types.c",
    "cc_emit.c",
    "cc_core.c",
    "cc_macro.c",
    "cc.c",
    "cc_globals.c",
]

WINDSM_SOURCES = [
    "Assembler/source.c",
    "Assembler/source_util.c",
    "Assembler/assembler.c",
    "Assembler/assembler_codegen.c",
    "Assembler/assembler_parser.c",
    "Assembler/assembler_directives.c",
    "Assembler/assembler_system.c",
    "Assembler/assembler_object.c",
    "Assembler/main.c",
]

WINDLD_SOURCES = [
    "Linker/linker.c",
    "Linker/linker_archive.c",
    "Linker/linker_script.c",
    "Linker/windld.c",
]

PICOLIBC_MESON_OPTIONS = [
    "-Dmultilib=false",
    "-Dtests=false",
    "-Dthread-local-storage=false",
    "-Datomic-ungetc=false",
    "-Derrno-function=false",
    "-Dsemihost=true",
    "-Dos-fallback=true",
    "-Dformat-default=double",
    "-Dio-long-long=true",
    "-Dio-c99-formats=true",
    "-Dio-float-exact=true",
    "-Dpicolibc-export=false",
]

QBE_SOURCES = [
    "main.c",
    "util.c",
    "parse.c",
    "abi.c",
    "cfg.c",
    "mem.c",
    "ssa.c",
    "alias.c",
    "load.c",
    "copy.c",
    "fold.c",
    "gvn.c",
    "gcm.c",
    "simpl.c",
    "ifopt.c",
    "live.c",
    "spill.c",
    "rega.c",
    "emit.c",
    "amd64/targ.c",
    "amd64/sysv.c",
    "amd64/isel.c",
    "amd64/emit.c",
    "amd64/winabi.c",
    "arm64/targ.c",
    "arm64/abi.c",
    "arm64/isel.c",
    "arm64/emit.c",
    "rv64/targ.c",
    "rv64/abi.c",
    "rv64/isel.c",
    "rv64/emit.c",
    "wind/targ.c",
    "wind/abi.c",
    "wind/isel.c",
    "wind/emit.c",
    "wind/emitdat.c",
    "wind/emitfin.c",
]

CPROC_SOURCES = [
    "attr.c",
    "decl.c",
    "eval.c",
    "expr.c",
    "init.c",
    "main.c",
    "map.c",
    "pp.c",
    "ppdef.c",
    "ppdir.c",
    "ppexpr.c",
    "scan.c",
    "scope.c",
    "stmt.c",
    "targ.c",
    "token.c",
    "tree.c",
    "type.c",
    "utf.c",
    "util.c",
    "qbe.c",
]


def find_tool(env_name: str, names: list[str], candidates: list[Path]) -> str:
    value = os.environ.get(env_name)
    if value:
        return value
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    for candidate in candidates:
        if candidate.exists():
            return str(candidate)
    raise SystemExit(f"wdos build: cannot find tool {names[0]} (set {env_name})")


def find_optional_tool(env_name: str, names: list[str], candidates: list[Path]) -> str | None:
    value = os.environ.get(env_name)
    if value:
        return value
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    for candidate in candidates:
        if candidate.exists():
            return str(candidate)
    return None


def run(command: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("  " + " ".join(command))
    result = subprocess.run(command, cwd=cwd, env=env)
    if result.returncode != 0:
        raise SystemExit(f"wdos build: command failed with exit code {result.returncode}")


def normalize_lines(data: bytes) -> bytes:
    return data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")


class Builder:
    def __init__(self, out_dir: Path, volume_blocks: int, memory_size: int) -> None:
        self.out_dir = out_dir
        self.nic_options: list[str] = []
        self.obj_dir = out_dir / "obj"
        self.toolchain_dir = self.obj_dir / "toolchain"
        self.stage_dir = out_dir / "stage"
        self.toolchain_dir.mkdir(parents=True, exist_ok=True)
        self.stage_dir.mkdir(parents=True, exist_ok=True)
        self.volume_blocks = volume_blocks
        self.memory_size = memory_size
        self.clang = find_tool("WIND_CLANG", ["clang"], [])
        self.windllc = find_tool(
            "WIND_LLVM_WINDLLC",
            ["windllc-llvm"],
            [ROOT / "Compiler" / "llvm" / "build" / "windllc-llvm.exe"],
        )
        self.windasm = find_tool("WIND_WINDASM", ["windasm"], [ROOT / "build" / "windasm.exe"])
        self.windld = find_tool("WIND_WINDLD", ["windld"], [ROOT / "build" / "windld.exe"])
        self.mkimage = find_tool("WDOS_MKIMAGE", ["wdos_mkimage"], [ROOT / "build" / "wdos_mkimage.exe"])
        self.emulator = str(ROOT / "build" / "emulator.exe")
        self.clang_resource_dir = os.environ.get("WIND_CLANG_RESOURCE_DIR", "")
        self.picolibc_build = Path(
            os.environ.get("WIND_PICOLIBC_BUILD", str(DEFAULT_PICOLIBC_BUILD))
        ).resolve()
        self._picolibc_platform_objects: list[Path] | None = None
        self._picolibc_ready = False
        self._meson_command: list[str] | None = None
        self._host_m2: Path | None = None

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
        for directory in build_network.include_dirs():
            command.extend(["-I", str(directory)])
        command.extend([str(source), "-o", str(ll_path)])
        run(command)
        llc_command = [self.windllc, str(ll_path), "-o", str(asm_path)]
        if extra_llc:
            llc_command.extend(extra_llc)
        run(llc_command)
        run([self.windasm, "-c", str(asm_path), "-o", str(output)])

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
            "-I", str(ROOT),
            "-I", str(WDOS_DIR / "include"),
            "-I", str(self.picolibc_build),
            "-I", str(PICOLIBC_DIR / "libc" / "include"),
        ])
        if extra_flags:
            command.extend(extra_flags)
        command.extend([str(source), "-o", str(ll_path)])
        run(command)
        run([self.windllc, str(ll_path), "-o", str(asm_path)])
        run([self.windasm, "-c", str(asm_path), "-o", str(output)])

    def assemble(self, source: Path, output: Path) -> None:
        run([self.windasm, "-c", str(source), "-o", str(output)])

    def build_kernel(self) -> Path:
        objects: list[Path] = []
        for source in sorted(KERNEL_DIR.glob("*.c")):
            output = self.obj_dir / f"{source.stem}.rwo"
            extra = None
            if source.name == "wdos_main.c":
                extra = ["--start", "entry", "--stack-top", str(KERNEL_STACK_TOP)]
            self.compile_c(source, output, extra)
            objects.append(output)
        for name in EXT2_SOURCES:
            source = FS_DIR / name
            output = self.obj_dir / f"{source.stem}.rwo"
            self.compile_c(source, output)
            objects.append(output)
        for source_name, source in [
            ("wdos_runtime", RUNTIME_DIR / "wdos_runtime.asm"),
            ("wind_disk", DISK_DIR / "wind_disk.asm"),
            ("wind_kbd", KBD_DIR / "wind_kbd.asm"),
        ]:
            output = self.obj_dir / f"{source_name}.rwo"
            self.assemble(source, output)
            objects.append(output)
        objects.extend(build_network.build_kernel_objects(self))
        image = self.out_dir / "wdos.img"
        command = [
            self.windld,
            "-T", str(WDOS_DIR / "wdos.ld"),
            "-o", str(image),
            "-e", "_start",
            *[str(item) for item in objects],
        ]
        run(command)
        return image

    def build_program(self, name: str, source: Path) -> Path:
        crt0 = self.obj_dir / "app_crt0.rwo"
        self.assemble(RUNTIME_DIR / "app_crt0.asm", crt0)
        wind_io = self.obj_dir / "wind_io.rwo"
        self.assemble(LIB_DIR / "wind_io.asm", wind_io)
        program_object = self.obj_dir / f"{name}.rwo"
        self.compile_c(source, program_object)
        image = self.out_dir / f"{name}.img"
        run([
            self.windld,
            "-T", str(WDOS_DIR / "app.ld"),
            "-o", str(image),
            "-e", "_start",
            str(program_object),
            str(crt0),
            str(wind_io),
        ])
        return image

    def build_firmware(self) -> tuple[Path, Path]:
        bootloader = self.out_dir / "bootloader.img"
        run([
            self.windasm,
            str(BOOT_DIR / "msgboot.asm"),
            "-o", str(bootloader),
            "-e", "start",
        ])
        keyboard = self.out_dir / "keyboard_firmware.img"
        run([
            self.windasm,
            str(KBD_DIR / "keyboard_firmware.asm"),
            "-o", str(keyboard),
            "-e", "entry",
        ])
        return bootloader, keyboard

    def _command_works(self, command: list[str], *extra: str) -> bool:
        try:
            result = subprocess.run(
                [*command, *extra],
                cwd=ROOT,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except OSError:
            return False
        return result.returncode == 0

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
            ROOT / ".temp" / "meson-venv" / "Scripts" / "meson.exe",
            ROOT / ".temp" / "meson-venv" / "bin" / "meson",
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
            ROOT / ".temp" / "meson-venv" / "Scripts" / "python.exe",
            ROOT / ".temp" / "meson-venv" / "bin" / "python",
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
        venv_dir = ROOT / ".temp" / "meson-venv"
        venv_dir.parent.mkdir(parents=True, exist_ok=True)
        print(f"wdos build: meson not found; preparing {venv_dir} ...")
        if not venv_dir.exists():
            result = subprocess.run([sys.executable, "-m", "venv", str(venv_dir)], cwd=ROOT)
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
                cwd=ROOT,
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
        return env

    def ensure_picolibc_build(self) -> Path:
        if self._picolibc_ready:
            return self.picolibc_build
        libc_archive = self.picolibc_build / "libc.a"
        fallback_archive = self.picolibc_build / "libos" / "fallback" / "libos-fallback.a"
        if libc_archive.exists() and fallback_archive.exists():
            self._picolibc_ready = True
            return self.picolibc_build
        if not PICOLIBC_DIR.exists():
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
                str(PICOLIBC_DIR),
                "--cross-file", str(PICOLIBC_DIR / "scripts" / "cross-wind.txt"),
                *PICOLIBC_MESON_OPTIONS,
            ]
            run(setup, cwd=ROOT, env=env)
        run([*meson, "compile", "-C", str(self.picolibc_build)], cwd=ROOT, env=env)
        if not libc_archive.exists() or not fallback_archive.exists():
            raise SystemExit("wdos build: picolibc build did not produce expected archives")
        self._picolibc_ready = True
        return self.picolibc_build

    def build_picolibc_platform(self) -> list[Path]:
        if self._picolibc_platform_objects is not None:
            return self._picolibc_platform_objects
        self.ensure_picolibc_build()
        objects: list[Path] = []
        for source in [
            LIBC_DIR / "wdos_picolibc.c",
            LIBC_DIR / "wdos_multi3.c",
        ]:
            output = self.toolchain_dir / f"{source.stem}.rwo"
            self.compile_wind_c(source, output)
            objects.append(output)
        start = self.toolchain_dir / "wdos_start.rwo"
        self.assemble(LIBC_DIR / "wdos_start.asm", start)
        objects.append(start)
        self._picolibc_platform_objects = objects
        return objects

    def link_picolibc_image(
        self,
        image: Path,
        objects: list[Path],
        linker_script: Path | None = None,
    ) -> None:
        build = self.ensure_picolibc_build()
        platform = self.build_picolibc_platform()
        script = linker_script or (LIBC_DIR / "wdos_picolibc.ld")
        run([
            self.windld,
            "-T", str(script),
            "-o", str(image),
            "-e", "_start",
            *[str(item) for item in objects],
            *[str(item) for item in platform],
            str(build / "libc.a"),
            str(build / "libos" / "fallback" / "libos-fallback.a"),
        ])

    def build_host_m2(self) -> Path:
        if self._host_m2 is not None:
            return self._host_m2
        override = os.environ.get("WDOS_HOST_M2")
        if override:
            self._host_m2 = Path(override)
            return self._host_m2
        if not M2_DIR.exists():
            raise SystemExit("wdos build: .repos/M2-Planet is missing; M2-Planet cannot be built")
        host_cc = find_optional_tool(
            "WIND_HOST_CC",
            ["gcc", "cc", "clang"],
            [],
        )
        if host_cc is None:
            raise SystemExit(
                "wdos build: cannot find a host C compiler for M2-Planet (set WIND_HOST_CC or WDOS_HOST_M2)"
            )
        output = self.toolchain_dir / ("M2-Planet-host.exe" if os.name == "nt" else "M2-Planet-host")
        run(
            [host_cc, "-O2", "-std=c99", "-D_GNU_SOURCE", "-I", ".", *HOST_M2_SOURCES, "-o", str(output)],
            cwd=M2_DIR,
        )
        self._host_m2 = output
        return output

    def build_m2_guest(self) -> tuple[Path, Path, Path]:
        if not M2LIBC_DIR.exists():
            raise SystemExit("wdos build: M2libc not found under .repos/M2-Planet")
        host_m2 = self.build_host_m2()
        libc_core = self.toolchain_dir / "libc-core.rwo"
        self.assemble(M2LIBC_DIR / "wind" / "libc-core.asm", libc_core)
        m2_crt0 = self.toolchain_dir / "m2_crt0.rwo"
        self.assemble(RUNTIME_DIR / "m2_crt0.asm", m2_crt0)
        assembly = self.toolchain_dir / "m2.s"
        arguments = [
            str(host_m2),
            "-A", "wind",
            "--expand-includes",
            "-I", M2LIBC_DIR.as_posix(),
        ]
        for source in M2_SOURCES:
            arguments.extend(["-f", (M2_DIR / source).as_posix()])
        for source in ["M2libc/bootstrappable.c", "M2libc/wind/bootstrap.c"]:
            arguments.extend(["-f", (M2_DIR / source).as_posix()])
        arguments.extend(["-o", assembly.as_posix()])
        run(arguments, cwd=ROOT)
        m2_object = self.toolchain_dir / "m2.rwo"
        self.assemble(assembly, m2_object)
        image = self.out_dir / "m2.img"
        run([
            self.windld,
            "-T", str(WDOS_DIR / "m2.ld"),
            "-o", str(image),
            "-e", "_start",
            str(m2_object),
            str(libc_core),
        ])
        return image, libc_core, m2_crt0

    def build_guest_tool(self, name: str, sources: list[str], prefix: str) -> Path:
        objects: list[Path] = []
        for source in sources:
            stem = Path(source).stem
            output = self.toolchain_dir / f"{prefix}_{stem}.rwo"
            self.compile_wind_c(ROOT / source, output)
            objects.append(output)
        image = self.out_dir / f"{name}.img"
        self.link_picolibc_image(image, objects)
        return image

    def build_guest_qbe(self) -> Path:
        if not QBE_DIR.exists():
            raise SystemExit("wdos build: .repos/QBE/QBE is missing; QBE cannot be built")
        objects: list[Path] = []
        for source in QBE_SOURCES:
            stem = source[:-2].replace("/", "_")
            output = self.toolchain_dir / f"qbe_{stem}.rwo"
            self.compile_wind_c(
                QBE_DIR / source,
                output,
                extra_flags=["-DDeftgt=T_wind", "-I", str(QBE_DIR)],
            )
            objects.append(output)
        image = self.out_dir / "qbe.img"
        self.link_picolibc_image(image, objects)
        return image

    def build_guest_cproc(self) -> Path:
        if not CPROC_DIR.exists():
            raise SystemExit("wdos build: .repos/QBE/CProc is missing; CProc cannot be built")
        objects: list[Path] = []
        for source in CPROC_SOURCES:
            stem = Path(source).stem
            output = self.toolchain_dir / f"cproc_{stem}.rwo"
            self.compile_wind_c(
                CPROC_DIR / source,
                output,
                extra_flags=["-DCPROC_DEFAULT_TARGET=\"wind\"", "-I", str(CPROC_DIR)],
            )
            objects.append(output)
        image = self.out_dir / "cproc.img"
        self.link_picolibc_image(image, objects)
        return image

    def build_pico_hello(self) -> Path:
        source = EXAMPLES_DIR / "hello.c"
        if not source.exists():
            raise SystemExit("wdos build: Examples/wdos/examples/hello.c is missing")
        output = self.toolchain_dir / "pico_hello.rwo"
        self.compile_wind_c(source, output)
        image = self.out_dir / "pico_hello.img"
        self.link_picolibc_image(image, [output])
        return image

    def build_lua(self) -> Path:
        if not LUA_DIR.exists():
            raise SystemExit("wdos build: .repos/lua is missing; Lua cannot be built")
        source = LUA_DIR / "onelua.c"
        if not source.exists():
            raise SystemExit("wdos build: .repos/lua/onelua.c is missing")
        output = self.toolchain_dir / "lua_wind.rwo"
        self.compile_wind_c(
            source,
            output,
            extra_flags=["-DLUA_USE_JUMPTABLE=0"],
        )
        image = self.out_dir / "lua.img"
        self.link_picolibc_image(image, [output])
        return image

    def build_quickjs(self) -> Path:
        if not QUICKJS_DIR.exists():
            raise SystemExit("wdos build: .repos/quickjs is missing; QuickJS cannot be built")
        required = [
            "quickjs.c",
            "quickjs-libc.c",
            "qjs.c",
            "cutils.c",
            "dtoa.c",
            "libregexp.c",
            "libunicode.c",
        ]
        for name in required:
            if not (QUICKJS_DIR / name).exists():
                raise SystemExit(f"wdos build: .repos/quickjs/{name} is missing")
        version_file = QUICKJS_DIR / "VERSION"
        version = (
            version_file.read_text(encoding="ascii").strip()
            if version_file.exists()
            else "2026-06-04"
        )
        preinclude = QUICKJS_PORT_DIR / "wind_quickjs_preinclude.h"
        if not preinclude.exists():
            raise SystemExit("wdos build: Examples/wdos/quickjs/wind_quickjs_preinclude.h is missing")
        # QuickJS's repl.c is a qjsc-generated file and is not checked into
        # upstream. Prefer a generated repl.c if the user built one, otherwise
        # use our tracked overlay generated from the same repl.js.
        repl_source = QUICKJS_DIR / "repl.c"
        if not repl_source.exists():
            repl_source = QUICKJS_PORT_DIR / "qjs_repl.c"
        if not repl_source.exists():
            raise SystemExit(
                "wdos build: QuickJS repl.c is missing and Examples/wdos/quickjs/qjs_repl.c is unavailable"
            )
        base_flags = [
            "-I", str(QUICKJS_DIR),
            "-I", str(QUICKJS_PORT_DIR),
            "-D_GNU_SOURCE",
            f'-DCONFIG_VERSION="{version}"',
            "-D__EMSCRIPTEN__",
        ]
        # Select QuickJS's portable timezone fallback branch: wdos picolibc's
        # struct tm has no tm_gmtoff. The forced header supplies the _msize()
        # stub used by that branch so no upstream source edit is needed.
        quickjs_flags = [
            *base_flags,
            "-D_WIN32",
            "-include", str(preinclude),
        ]
        sources = [
            ("qjs_quickjs", QUICKJS_DIR / "quickjs.c", quickjs_flags),
            ("qjs_quickjs-libc", QUICKJS_DIR / "quickjs-libc.c", base_flags),
            ("qjs_cutils", QUICKJS_DIR / "cutils.c", base_flags),
            ("qjs_dtoa", QUICKJS_DIR / "dtoa.c", base_flags),
            ("qjs_libregexp", QUICKJS_DIR / "libregexp.c", base_flags),
            ("qjs_libunicode", QUICKJS_DIR / "libunicode.c", base_flags),
            ("qjs_qjs", QUICKJS_DIR / "qjs.c", base_flags),
            ("qjs_repl", repl_source, base_flags),
            ("qjs_compat", QUICKJS_PORT_DIR / "wdos_quickjs_compat.c", base_flags),
        ]
        objects: list[Path] = []
        for name, source, extra_flags in sources:
            output = self.toolchain_dir / f"{name}.rwo"
            self.compile_wind_c(source, output, extra_flags)
            objects.append(output)
        image = self.out_dir / "qjs.img"
        self.link_picolibc_image(
            image,
            objects,
            linker_script=QUICKJS_PORT_DIR / "qjs.ld",
        )
        return image

    def build_tree(self) -> Path:
        objects: list[Path] = []
        for source in [
            TREE_PORT_DIR / "tree.c",
            TREE_PORT_DIR / "color.c",
            TREE_PORT_DIR / "pattern.c",
            TREE_PORT_DIR / "options.c",
            TREE_PORT_DIR / "util.c",
        ]:
            output = self.toolchain_dir / f"tree_{source.stem}.rwo"
            self.compile_wind_c(source, output)
            objects.append(output)
        image = self.out_dir / "tree.img"
        self.link_picolibc_image(image, objects)
        return image

    def stage_text(self, source: Path, dos_path: str) -> tuple[Path, str]:
        parts = [part for part in dos_path.split("/") if part]
        target = self.stage_dir.joinpath(*parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(normalize_lines(source.read_bytes()))
        return target, dos_path

    def collect_toolchain_files(
        self,
        m2_image: Path,
        libc_core: Path,
        m2_crt0: Path,
        windasm_image: Path,
        windld_image: Path,
        pico_hello_image: Path,
        qbe_image: Path | None = None,
        cproc_image: Path | None = None,
        lua_image: Path | None = None,
        qjs_image: Path | None = None,
        tree_image: Path | None = None,
    ) -> list[tuple[Path, str]]:
        files: list[tuple[Path, str]] = [
            (m2_image, "/m2.img"),
            (windasm_image, "/windasm.img"),
            (windld_image, "/windld.img"),
            (pico_hello_image, "/pico_hello.img"),
            (libc_core, "/libc-core.rwo"),
            (m2_crt0, "/m2_crt0.rwo"),
            self.stage_text(RUNTIME_DIR / "m2_crt0.asm", "/m2_crt0.asm"),
            self.stage_text(WDOS_DIR / "m2.ld", "/m2.ld"),
            self.stage_text(WDOS_DIR / "app.ld", "/app.ld"),
        ]
        for source in sorted(M2LIBC_DIR.rglob("*")):
            if not source.is_file():
                continue
            relative = source.relative_to(M2LIBC_DIR)
            if relative.parts and relative.parts[0] == "test":
                continue
            files.append(self.stage_text(source, "/m2libc/" + relative.as_posix()))
        for pattern in ("*.c", "*.lua", "*.js"):
            for source in sorted(EXAMPLES_DIR.glob(pattern)):
                files.append(self.stage_text(source, "/examples/" + source.name))
        if qbe_image is not None:
            files.append((qbe_image, "/qbe.img"))
        if cproc_image is not None:
            files.append((cproc_image, "/cproc.img"))
        if lua_image is not None:
            files.append((lua_image, "/lua.img"))
            lua_test = LUA_PORT_DIR / "lua_test.lua"
            if lua_test.exists():
                files.append(self.stage_text(lua_test, "/lua_test.lua"))
        if qjs_image is not None:
            files.append((qjs_image, "/qjs.img"))
            qjs_test = QUICKJS_PORT_DIR / "qjs_test.js"
            if qjs_test.exists():
                files.append(self.stage_text(qjs_test, "/qjs_test.js"))
        if tree_image is not None:
            files.append((tree_image, "/tree.img"))
        for source in sorted((PICOLIBC_DIR / "libc" / "include").rglob("*.h")):
            if source.is_file():
                relative = source.relative_to(PICOLIBC_DIR / "libc" / "include")
                files.append(self.stage_text(source, "/picolibc/include/" + relative.as_posix()))
        files.append(self.stage_text(self.picolibc_build / "picolibc.h", "/picolibc/include/picolibc.h"))
        if CPROC_INCLUDE_DIR.exists():
            for source in sorted(CPROC_INCLUDE_DIR.glob("*")):
                if source.is_file():
                    files.append(self.stage_text(source, "/cproc/include/" + source.name))
        build = self.picolibc_build
        platform = self.build_picolibc_platform()
        files.extend([
            (build / "libc.a", "/picolibc/libc.a"),
            (build / "libos" / "fallback" / "libos-fallback.a", "/picolibc/libos-fallback.a"),
            self.stage_text(LIBC_DIR / "wdos_picolibc.ld", "/picolibc/wdos_picolibc.ld"),
        ])
        for object_path in platform:
            files.append((object_path, f"/picolibc/{object_path.name}"))
        return files

    def create_image(
        self,
        kernel: Path,
        programs: list[tuple[str, Path]],
        bootloader: Path,
        keyboard: Path,
        extra_files: list[tuple[Path, str]] | None = None,
    ) -> tuple[Path, Path]:
        run_dir = self.out_dir / "run"
        command = [
            self.mkimage,
            "-o", str(run_dir),
            "--dos", str(kernel),
            "--bootloader", str(bootloader.resolve()),
            "--keyboard", str(keyboard.resolve()),
            "--memory-size", hex(self.memory_size),
            "--volume-blocks", str(self.volume_blocks),
            "--volume-label", "wdos",
        ]
        for name, image in programs:
            command.extend(["--file", str(image), f"/{name}.img"])
        for host_path, dos_path in extra_files or []:
            command.extend(["--file", str(host_path), dos_path])
        command.extend(self.nic_options)
        run(command)
        return run_dir / "config.bin", run_dir / "ssd.img"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default=str(ROOT / ".temp" / "wdos"), help="output directory")
    parser.add_argument(
        "--volume-blocks",
        type=int,
        default=DEFAULT_VOLUME_BLOCKS,
        help="ext2 volume size in 4096-byte blocks",
    )
    parser.add_argument(
        "--memory-size",
        type=lambda value: int(value, 0),
        default=MEMORY_SIZE,
        help="guest memory size in bytes",
    )
    parser.add_argument(
        "--skip-toolchain",
        action="store_true",
        help="skip building/staging M2-Planet, guest windasm/windld and picolibc",
    )
    build_network.add_arguments(parser)
    parser.add_argument("--run", action="store_true", help="run the emulator after building")
    arguments = parser.parse_args()
    nic_options = build_network.collect_options(arguments)

    out_dir = Path(arguments.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "obj").mkdir(parents=True, exist_ok=True)
    builder = Builder(out_dir, arguments.volume_blocks, arguments.memory_size)
    builder.nic_options = nic_options

    print("building wdos kernel...")
    kernel = builder.build_kernel()
    print("building programs...")
    programs: list[tuple[str, Path]] = []
    for source in sorted(PROGRAMS_DIR.glob("*.c")):
        programs.append((source.stem, builder.build_program(source.stem, source)))

    extra_files: list[tuple[Path, str]] = []
    if not arguments.skip_toolchain:
        if M2_DIR.exists() and PICOLIBC_DIR.exists():
            print("building guest toolchain (M2-Planet + picolibc)...")
            m2_image, libc_core, m2_crt0 = builder.build_m2_guest()
            windasm_image = builder.build_guest_tool("windasm", WINDSM_SOURCES, "windasm")
            windld_image = builder.build_guest_tool("windld", WINDLD_SOURCES, "windld")
            pico_hello_image = builder.build_pico_hello()
            qbe_image = builder.build_guest_qbe() if QBE_DIR.exists() else None
            cproc_image = builder.build_guest_cproc() if CPROC_DIR.exists() else None
            lua_image = builder.build_lua() if LUA_DIR.exists() else None
            qjs_image = builder.build_quickjs() if QUICKJS_DIR.exists() else None
            tree_image = builder.build_tree()
            extra_files = builder.collect_toolchain_files(
                m2_image,
                libc_core,
                m2_crt0,
                windasm_image,
                windld_image,
                pico_hello_image,
                qbe_image,
                cproc_image,
                lua_image,
                qjs_image,
                tree_image,
            )
        else:
            print("skipping guest toolchain: .repos/M2-Planet or .repos/picolibc not found")
    else:
        print("skipping guest toolchain (--skip-toolchain)")

    print("building firmware images...")
    bootloader, keyboard = builder.build_firmware()
    print("packing SSD image...")
    config_path, ssd_path = builder.create_image(
        kernel,
        programs,
        bootloader,
        keyboard,
        extra_files,
    )
    print(f"done: python {Path(__file__).relative_to(ROOT)} -> {out_dir}")
    print(f"run:  {builder.emulator} {config_path} --disk {ssd_path}")
    if arguments.run:
        return subprocess.run([builder.emulator, str(config_path), "--disk", str(ssd_path)]).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
