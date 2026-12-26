"""Build and run the bare-metal RTC demo on the RISC-Wind emulator."""
import argparse
import pathlib
import shutil
import subprocess
import sys


def run(command, cwd):
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            f"command failed ({result.returncode}): {' '.join(map(str, command))}\n"
            f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}"
        )
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--clang", required=True)
    parser.add_argument("--windllc", required=True)
    parser.add_argument("--windasm", required=True)
    parser.add_argument("--windld", required=True)
    parser.add_argument("--emulator", required=True)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "rtc_demo_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    clang_base = [
        arguments.clang,
        "--target=riscv64-unknown-elf",
        "-nostdinc",
        "-I", str(root / "Firmware" / "include"),
        "-D__wind__=1",
        "-D__WIND__=1",
        "-U__SIZEOF_INT128__",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-stack-protector",
        "-O2",
        "-S",
        "-emit-llvm",
    ]

    sources = [
        ("rtc_demo", root / "Firmware" / "RTC" / "rtc_demo.c", True),
        ("rtc_time", root / "Firmware" / "RTC" / "rtc_time.c", False),
    ]
    objects = []
    for name, source, is_entry in sources:
        ll = work / f"{name}.ll"
        asm = work / f"{name}.s"
        obj = work / f"{name}.rwo"
        run([*clang_base, str(source), "-o", str(ll)], root)
        llc = [arguments.windllc, str(ll), "-o", str(asm)]
        if is_entry:
            llc.extend(["--start", "entry", "--stack-top", "0x1F0000"])
        run(llc, root)
        run([arguments.windasm, "-c", str(asm), "-o", str(obj)], root)
        objects.append(obj)

    for asm_source, name in [
        ("Firmware/RTC/wind_rtc.asm", "wind_rtc.rwo"),
        ("Lib/wind_io.asm", "wind_io.rwo"),
    ]:
        obj = work / name
        run([arguments.windasm, "-c", str(root / asm_source), "-o", str(obj)], root)
        objects.append(obj)

    image = work / "rtc_demo.img"
    run([
        arguments.windld,
        "-T", str(root / "Firmware" / "RTC" / "rtc.ld"),
        "-o", str(image),
        "-e", "_start",
        *[str(item) for item in objects],
    ], root)

    bootloader = work / "bootloader.img"
    run([
        arguments.windasm,
        str(root / "Firmware" / "BootLoader" / "bootloader.asm"),
        "-o", str(bootloader),
        "-e", "start",
    ], root)

    run_dir = work / "run"
    run([
        sys.executable,
        str(root / "Scripts" / "make_runable_img.py"),
        "--nic-backend", "none",
        str(image),
        str(bootloader),
        str(run_dir),
        "0x200000",
        "",
        "0",
    ], root)

    result = run([
        arguments.emulator,
        str(run_dir / "config.bin"),
        "--disk", str(run_dir / "ssd.img"),
        "--max-steps", "50000000",
    ], root)
    output = result.stdout
    expected = [
        "RTC DEMO",
        "loaded: 1000000000 2001-09-09 01:46:40",
        "frozen: 1000000000",
        "alarm: 1000000001 2001-09-09 01:46:41",
        "roundtrip: 1000000001",
        "RTC DONE",
    ]
    for needle in expected:
        if needle not in output:
            raise RuntimeError(f"RTC demo output missing '{needle}'\n--- output ---\n{output}")
    print("rtc_demo_test: passed")


if __name__ == "__main__":
    main()
