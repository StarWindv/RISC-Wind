"""Build and run the bare-metal real-internet demo (DHCP/DNS/HTTP/TCP/UDP/ICMP)."""
import argparse
import pathlib
import shutil
import subprocess
import sys


def run(command, cwd, timeout=180, check=True):
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    if check and result.returncode != 0:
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
    work = root / ".temp" / "internet_demo"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    clang_base = [
        arguments.clang,
        "--target=riscv64-unknown-elf",
        "-nostdinc",
        "-I", str(root / "Firmware" / "include"),
        "-I", str(root / "Firmware" / "Network"),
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
    network_dir = root / "Firmware" / "Network"
    objects = []
    library_sources = [network_dir / "wind_nic.c"] + sorted(
        path for path in network_dir.glob("net_*.c")
        if path.name not in ("net_demo.c", "internet_demo.c")
    )
    for source in library_sources + [network_dir / "internet_demo.c"]:
        is_entry = source.name == "internet_demo.c"
        ll = work / f"{source.stem}.ll"
        asm = work / f"{source.stem}.s"
        obj = work / f"{source.stem}.rwo"
        run([*clang_base, str(source), "-o", str(ll)], root)
        llc = [arguments.windllc, str(ll), "-o", str(asm)]
        if is_entry:
            llc.extend(["--start", "entry", "--stack-top", "0x1F0000"])
        run(llc, root)
        run([arguments.windasm, "-c", str(asm), "-o", str(obj)], root)
        objects.append(obj)

    for asm_source, name in [
        ("Firmware/Network/wind_net_asm.asm", "wind_net_asm.rwo"),
        ("Lib/wind_io.asm", "wind_io.rwo"),
    ]:
        obj = work / name
        run([arguments.windasm, "-c", str(root / asm_source), "-o", str(obj)], root)
        objects.append(obj)

    image = work / "internet_demo.img"
    run([
        arguments.windld,
        "-T", str(network_dir / "network.ld"),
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
        "--nic-backend", "nat",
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
        "--max-steps", "600000000",
    ], root, timeout=90, check=False)
    output = result.stdout + result.stderr
    expected = ["DHCP OK", "ICMP OK", "DNS OK", "HTTP OK", "UDP OK", "INTERNET DEMO DONE"]
    missing = [needle for needle in expected if needle not in output]
    if result.returncode != 0 or missing:
        raise RuntimeError(
            f"internet demo failed (exit {result.returncode}), missing={missing}\n--- output ---\n{output}"
        )
    print(output)
    print("internet_demo: passed")


if __name__ == "__main__":
    main()
