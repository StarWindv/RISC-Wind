#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Phase 0 reproducible benchmark runner for RISC-Wind emulator."""
from __future__ import annotations

import argparse
import pathlib
import statistics
import subprocess
import time


ROOT = pathlib.Path(__file__).resolve().parents[1]
LLVM_CLANG = "/opt/homebrew/opt/llvm@18/bin/clang"
WINDLLC = ROOT / "Compiler/llvm/build/windllc-llvm"


def resolve_build_dir(explicit: str | None) -> pathlib.Path:
    if explicit:
        return (ROOT / explicit).resolve() if not pathlib.Path(explicit).is_absolute() else pathlib.Path(explicit)
    for candidate in ("build-release", "build"):
        path = ROOT / candidate
        if (path / "emulator").exists():
            return path
    raise SystemExit("bench_phase0: no build directory found (build build-release or build first)")


def build_c_bench(src: pathlib.Path, work: pathlib.Path, build_dir: pathlib.Path, name: str, link_io: bool) -> pathlib.Path:
    work.mkdir(parents=True, exist_ok=True)
    ll = work / f"{name}.ll"
    asm = work / f"{name}.s"
    rwo = work / f"{name}.rwo"
    img = work / f"{name}.img"

    subprocess.run(
        [
            LLVM_CLANG,
            "--target=riscv64-unknown-elf",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-O2",
            "-S",
            "-emit-llvm",
            str(src),
            "-o",
            str(ll),
        ],
        check=True,
        cwd=ROOT,
    )
    subprocess.run([str(WINDLLC), str(ll), "-o", str(asm), "--start", "entry"], check=True, cwd=ROOT)
    subprocess.run([str(build_dir / "windasm"), "-c", str(asm), "-o", str(rwo)], check=True, cwd=ROOT)

    objects = [str(rwo)]
    if link_io:
        io_rwo = work / "wind_io.rwo"
        subprocess.run([str(build_dir / "windasm"), "-c", "Lib/wind_io.asm", "-o", str(io_rwo)], check=True, cwd=ROOT)
        objects.append(str(io_rwo))
    subprocess.run(
        [str(build_dir / "windld"), "-T", "Examples/app.ld", "-o", str(img), "-e", "_start", *objects],
        check=True,
        cwd=ROOT,
    )
    return img


def run_bench(
    emulator: pathlib.Path,
    label: str,
    img: pathlib.Path,
    work: pathlib.Path,
    bootloader: pathlib.Path,
    max_steps: int = 0,
    repeats: int = 3,
) -> None:
    run_dir = work / f"run_{label}"
    subprocess.run(
        [
            "python3",
            "Scripts/make_runable_img.py",
            str(img),
            str(bootloader),
            str(run_dir),
            "0x400000",
        ],
        check=True,
        cwd=ROOT,
    )
    cmd = [str(emulator), str(run_dir / "config.bin"), "--disk", str(run_dir / "ssd.img"), "--stats"]
    if max_steps > 0:
        cmd.extend(["--max-steps", str(max_steps)])
    times: list[float] = []
    last_out = ""
    last_err = ""
    for _ in range(repeats):
        t0 = time.perf_counter()
        res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, check=True)
        times.append(time.perf_counter() - t0)
        last_out = res.stdout.strip()
        last_err = res.stderr.strip()
    median_s = statistics.median(times)
    tail = last_out.splitlines()[-1:] if last_out else []
    stats_lines = [line for line in last_err.splitlines() if line.startswith("[STATS]")]
    stats_text = f"  {stats_lines[-1]}" if stats_lines else ""
    print(f"[{label:16s}] wall={median_s:.4f} s (runs={[round(t, 4) for t in times]}){stats_text}  out={tail}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Run RISC-Wind Phase 0 CPU benchmarks.")
    parser.add_argument("--build-dir", default=None, help="CMake build directory (default: build-release or build)")
    parser.add_argument("--repeats", type=int, default=3, help="Number of timed runs per benchmark")
    args = parser.parse_args()

    build_dir = resolve_build_dir(args.build_dir)
    emulator = build_dir / "emulator"
    work = ROOT / ".temp/bench_phase0"
    work.mkdir(parents=True, exist_ok=True)
    bootloader = work / "bootloader.img"
    subprocess.run(
        [str(build_dir / "windasm"), "Firmware/BootLoader/msgboot.asm", "-o", str(bootloader), "-e", "start"],
        check=True,
        cwd=ROOT,
    )

    io_img = build_c_bench(ROOT / "Examples/io_demo.c", work, build_dir, "io_demo", link_io=True)
    fib_img = build_c_bench(ROOT / "Examples/fib30.c", work, build_dir, "fib30", link_io=False)
    memcpy_img = build_c_bench(ROOT / "Benchmarks/bench_memcpy.c", work, build_dir, "bench_memcpy", link_io=True)

    print(f"Using build dir: {build_dir.relative_to(ROOT)}")
    run_bench(emulator, "fixed_20M_steps", fib_img, work, bootloader, max_steps=20_000_000, repeats=args.repeats)
    run_bench(emulator, "fib30_full", fib_img, work, bootloader, max_steps=0, repeats=args.repeats)
    run_bench(emulator, "memcpy_full", memcpy_img, work, bootloader, max_steps=0, repeats=args.repeats)
    run_bench(emulator, "io_demo_full", io_img, work, bootloader, max_steps=0, repeats=args.repeats)


if __name__ == "__main__":
    main()
