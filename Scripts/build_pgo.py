#!/usr/bin/env python3
"""Two-stage Clang PGO build helper for the emulator.

Example on Windows PowerShell:
    python Scripts/build_pgo.py instrument
    $env:LLVM_PROFILE_FILE = "$PWD/.temp/pgo/emulator.profraw"
    .temp/build-pgo-gen/emulator.exe .temp/bench/run/config.bin --disk .temp/bench/run/ssd.img
    python Scripts/build_pgo.py merge
    python Scripts/build_pgo.py optimize

The final binary is written to .temp/build-pgo/emulator.exe.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PGO_DIR = ROOT / ".temp" / "pgo"
RESOURCE_DIR = PGO_DIR / "clang-resource"
RUNTIME_DIR = PGO_DIR / "profile-runtime"
SHIM_SOURCE = PGO_DIR / "profshim.c"
SHIM_OBJECT = PGO_DIR / "profshim.o"
GEN_BUILD_DIR = ROOT / ".temp" / "build-pgo-gen"
USE_BUILD_DIR = ROOT / ".temp" / "build-pgo"
DEFAULT_PROFILE = PGO_DIR / "emulator.profdata"


def run(command: list[str], *, cwd: Path | None = None, capture: bool = False) -> subprocess.CompletedProcess[str]:
    print("  " + " ".join(str(item) for item in command))
    result = subprocess.run(
        [str(item) for item in command],
        cwd=ROOT if cwd is None else cwd,
        text=True,
        capture_output=capture,
    )
    if result.returncode != 0:
        if capture:
            sys.stdout.write(result.stdout)
            sys.stderr.write(result.stderr)
        raise SystemExit(f"build_pgo: command failed with exit code {result.returncode}")
    return result


def read_cmake_cache_value(name: str) -> str | None:
    cache = ROOT / "build" / "CMakeCache.txt"
    if not cache.exists():
        return None
    pattern = re.compile(rf"^{re.escape(name)}(?::[^=]*)?=(.*)$")
    for line in cache.read_text(encoding="utf-8", errors="ignore").splitlines():
        match = pattern.match(line)
        if match and match.group(1).strip():
            return match.group(1).strip()
    return None


def find_clang(explicit: str | None) -> Path:
    candidate = explicit or os.environ.get("WIND_CLANG") or read_cmake_cache_value("CMAKE_C_COMPILER")
    if candidate and Path(candidate).exists():
        return Path(candidate).resolve()
    found = shutil.which("clang")
    if found:
        return Path(found).resolve()
    raise SystemExit("build_pgo: cannot find clang (pass --clang or set WIND_CLANG)")


def find_llvm_root(explicit: str | None, clang: Path) -> Path:
    candidate = explicit or os.environ.get("LLVM_ROOT") or read_cmake_cache_value("LLVM_ROOT")
    if candidate and Path(candidate).exists():
        return Path(candidate).resolve()
    result = subprocess.run(
        [str(clang), "-print-resource-dir"],
        text=True,
        capture_output=True,
    )
    if result.returncode == 0:
        resource = Path(result.stdout.strip())
        for parent in resource.parents:
            if (parent / "bin" / "llvm-profdata.exe").exists() or (parent / "bin" / "llvm-profdata").exists():
                return parent
    raise SystemExit("build_pgo: cannot locate LLVM root (pass --llvm-root or set LLVM_ROOT)")


def find_llvm_tool(llvm_root: Path, name: str) -> Path:
    for suffix in (".exe", ""):
        candidate = llvm_root / "bin" / (name + suffix)
        if candidate.exists():
            return candidate
    raise SystemExit(f"build_pgo: cannot find {name} under {llvm_root / 'bin'}")


def find_source_resource(llvm_root: Path, clang: Path) -> Path:
    result = subprocess.run([str(clang), "-print-resource-dir"], text=True, capture_output=True)
    if result.returncode == 0:
        candidate = Path(result.stdout.strip())
        if (candidate / "include" / "stdbool.h").exists():
            return candidate
    clang_lib = llvm_root / "lib" / "clang"
    if clang_lib.exists():
        candidates = sorted(
            [path for path in clang_lib.iterdir() if (path / "include" / "stdbool.h").exists()],
            key=lambda path: path.name,
        )
        if candidates:
            return candidates[-1]
    raise SystemExit("build_pgo: cannot find clang resource include directory")


def prepare_environment(clang: Path, llvm_root: Path, *, force: bool = False) -> tuple[Path, Path]:
    PGO_DIR.mkdir(parents=True, exist_ok=True)
    if force and RESOURCE_DIR.exists():
        shutil.rmtree(RESOURCE_DIR)
    if force and RUNTIME_DIR.exists():
        shutil.rmtree(RUNTIME_DIR)
    RESOURCE_DIR.mkdir(parents=True, exist_ok=True)
    RUNTIME_DIR.mkdir(parents=True, exist_ok=True)

    source_resource = find_source_resource(llvm_root, clang)
    include_dst = RESOURCE_DIR / "include"
    if not (include_dst / "stdbool.h").exists():
        print(f"copying clang resource headers from {source_resource} ...")
        shutil.copytree(source_resource / "include", include_dst, dirs_exist_ok=True)

    runtime_dir = RESOURCE_DIR / "lib" / "windows" if os.name == "nt" else RESOURCE_DIR / "lib" / "linux"
    runtime_dir.mkdir(parents=True, exist_ok=True)
    profile_archive = runtime_dir / "libclang_rt.profile-x86_64.a"
    if not profile_archive.exists():
        existing = source_resource / "lib" / "windows" / "libclang_rt.profile-x86_64.a"
        if existing.exists():
            shutil.copyfile(existing, profile_archive)
        else:
            profile_lib = source_resource / "lib" / "windows" / "clang_rt.profile-x86_64.lib"
            if not profile_lib.exists():
                raise SystemExit(f"build_pgo: profile runtime not found under {source_resource}")
            print(f"repackaging {profile_lib.name} for MinGW clang ...")
            extracted = RUNTIME_DIR / "extracted"
            if extracted.exists():
                shutil.rmtree(extracted)
            extracted.mkdir(parents=True)
            llvm_ar = find_llvm_tool(llvm_root, "llvm-ar")
            llvm_objcopy = find_llvm_tool(llvm_root, "llvm-objcopy")
            run([llvm_ar, "x", profile_lib], cwd=extracted)
            objects = sorted(extracted.glob("*.obj"))
            if not objects:
                raise SystemExit("build_pgo: profile runtime archive contained no .obj members")
            for obj in objects:
                run([llvm_objcopy, "--remove-section=.drectve", obj, obj], cwd=extracted)
            run([llvm_ar, "rcs", profile_archive, *objects], cwd=extracted)

    if not SHIM_SOURCE.exists() or force:
        SHIM_SOURCE.write_text(
            "unsigned long long __security_cookie = 0x2B992DDFA232ULL;\n"
            "void __security_check_cookie(unsigned long long cookie) { (void)cookie; }\n"
            "void __chkstk(void) {}\n"
            "unsigned long long __llvm_profile_counter_bias = 0;\n",
            encoding="utf-8",
        )
    if not SHIM_OBJECT.exists() or force or SHIM_OBJECT.stat().st_mtime < SHIM_SOURCE.stat().st_mtime:
        run([clang, "-O2", "-c", SHIM_SOURCE, "-o", SHIM_OBJECT])

    return RESOURCE_DIR, SHIM_OBJECT


def configure_and_build(
    build_dir: Path,
    target: str,
    clang: Path,
    llvm_root: Path,
    release_flags: str,
    *,
    resource_dir: Path | None = None,
    linker_flags: str | None = None,
    extra_cmake: list[str] | None = None,
) -> Path:
    command = [
        "cmake",
        "-S", ROOT,
        "-B", build_dir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_C_COMPILER={clang}",
        f"-DLLVM_ROOT={llvm_root}",
        f"-DCMAKE_C_FLAGS_RELEASE={release_flags}",
    ]
    if resource_dir is not None:
        command.append(f"-DLLVM_RESOURCE_DIR={resource_dir}")
    if linker_flags:
        command.append(f"-DCMAKE_EXE_LINKER_FLAGS={linker_flags}")
    if extra_cmake:
        command.extend(extra_cmake)
    run(command)
    run(["cmake", "--build", build_dir, "--target", target])
    binary = build_dir / (target + (".exe" if os.name == "nt" else ""))
    if not binary.exists():
        raise SystemExit(f"build_pgo: expected binary not found: {binary}")
    return binary


def llvm_lld_flag(llvm_root: Path) -> str:
    for name in ("ld.lld.exe", "ld.lld"):
        candidate = llvm_root / "bin" / name
        if candidate.exists():
            return f"-fuse-ld={candidate.as_posix()}"
    return "-fuse-ld=lld"


def cmd_prepare(args: argparse.Namespace) -> None:
    clang = find_clang(args.clang)
    llvm_root = find_llvm_root(args.llvm_root, clang)
    resource_dir, shim = prepare_environment(clang, llvm_root, force=args.force)
    print(f"clang: {clang}")
    print(f"llvm_root: {llvm_root}")
    print(f"pgo resource dir: {resource_dir}")
    print(f"pgo shim object: {shim}")


def cmd_instrument(args: argparse.Namespace) -> None:
    clang = find_clang(args.clang)
    llvm_root = find_llvm_root(args.llvm_root, clang)
    resource_dir, shim = prepare_environment(clang, llvm_root, force=args.force)
    linker_flags = (
        f"-resource-dir {resource_dir.as_posix()} "
        f"{llvm_lld_flag(llvm_root)} "
        f"-Wl,--allow-multiple-definition {shim.as_posix()}"
    )
    binary = configure_and_build(
        GEN_BUILD_DIR,
        args.target,
        clang,
        llvm_root,
        "-O3 -DNDEBUG -fprofile-instr-generate",
        resource_dir=resource_dir,
        linker_flags=linker_flags,
    )
    print(f"\ninstrumented binary: {binary}")
    print("Run it on your training workload, for example:")
    print(f'  $env:LLVM_PROFILE_FILE="{PGO_DIR / "emulator.profraw"}"')
    print(f"  {binary} <config.bin> --disk <ssd.img>")


def cmd_merge(args: argparse.Namespace) -> None:
    clang = find_clang(args.clang)
    llvm_root = find_llvm_root(args.llvm_root, clang)
    llvm_profdata = find_llvm_tool(llvm_root, "llvm-profdata")
    raw_files = [Path(item) for item in args.raw] if args.raw else sorted(PGO_DIR.glob("*.profraw"))
    if not raw_files:
        raise SystemExit(f"build_pgo: no .profraw files found under {PGO_DIR}")
    output = Path(args.output) if args.output else DEFAULT_PROFILE
    output.parent.mkdir(parents=True, exist_ok=True)
    run([llvm_profdata, "merge", "-o", output, *raw_files])
    print(f"merged profile: {output}")


def cmd_optimize(args: argparse.Namespace) -> None:
    clang = find_clang(args.clang)
    llvm_root = find_llvm_root(args.llvm_root, clang)
    profile = Path(args.profile) if args.profile else DEFAULT_PROFILE
    if not profile.exists():
        raise SystemExit(f"build_pgo: profile not found: {profile} (run merge first)")
    binary = configure_and_build(
        USE_BUILD_DIR,
        args.target,
        clang,
        llvm_root,
        f"-O3 -DNDEBUG -fprofile-instr-use={profile.as_posix()}",
    )
    print(f"\nPGO-optimized binary: {binary}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--clang", help="clang executable path")
    parser.add_argument("--llvm-root", help="LLVM installation root")
    parser.add_argument("--target", default="emulator", help="CMake target to build (default: emulator)")
    subparsers = parser.add_subparsers(dest="command", required=True)

    prepare = subparsers.add_parser("prepare", help="prepare profile runtime and shim only")
    prepare.add_argument("--force", action="store_true")
    prepare.set_defaults(handler=cmd_prepare)

    instrument = subparsers.add_parser("instrument", help="build the profile-instrumented binary")
    instrument.add_argument("--force", action="store_true")
    instrument.set_defaults(handler=cmd_instrument)

    merge = subparsers.add_parser("merge", help="merge collected .profraw files")
    merge.add_argument("--raw", action="append", help=".profraw file (repeatable; default: all under .temp/pgo)")
    merge.add_argument("--output", help="output .profdata path")
    merge.set_defaults(handler=cmd_merge)

    optimize = subparsers.add_parser("optimize", help="build with the merged profile")
    optimize.add_argument("--profile", help=".profdata path (default: .temp/pgo/emulator.profdata)")
    optimize.set_defaults(handler=cmd_optimize)

    args = parser.parse_args()
    args.handler(args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
