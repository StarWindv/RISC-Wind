"""Build and run the bare-metal picolibc POSIX socket demo."""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from run_network_test import TestServices, run  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--clang", required=True)
    parser.add_argument("--clang-resource-dir", default="")
    parser.add_argument("--windllc", required=True)
    parser.add_argument("--windasm", required=True)
    parser.add_argument("--windld", required=True)
    parser.add_argument("--emulator", required=True)
    parser.add_argument("--wdos-mkimage", default="")
    parser.add_argument("--picolibc-build", default=None)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "picolibc_network_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    picolibc_dir = root / ".repos" / "picolibc"
    picolibc_build = (
        pathlib.Path(arguments.picolibc_build).resolve()
        if arguments.picolibc_build
        else root / ".temp" / "picolibc-wind-build"
    )
    os.environ["WIND_CLANG"] = arguments.clang
    os.environ["WIND_LLVM_WINDLLC"] = arguments.windllc
    os.environ["WIND_WINDASM"] = arguments.windasm
    os.environ["WIND_WINDLD"] = arguments.windld
    os.environ["WIND_EMULATOR"] = arguments.emulator
    if arguments.wdos_mkimage:
        os.environ["WDOS_MKIMAGE"] = arguments.wdos_mkimage
    if arguments.clang_resource_dir:
        os.environ["WIND_CLANG_RESOURCE_DIR"] = arguments.clang_resource_dir
    sys.path.insert(0, str(root / "Examples" / "wdos"))
    libc_archive = picolibc_build / "libc.a"
    semihost_archive = picolibc_build / "libos" / "semihost" / "libsemihost.a"
    if (
        not libc_archive.exists()
        or libc_archive.stat().st_size < 1024
        or not semihost_archive.exists()
        or semihost_archive.stat().st_size < 256
    ):
        import build as wdos_build  # noqa: E402
        picolibc_build = wdos_build.Builder(work, 4096, 0x4000000).ensure_picolibc_build()
        libc_archive = picolibc_build / "libc.a"
        semihost_archive = picolibc_build / "libos" / "semihost" / "libsemihost.a"
    else:
        socket_source = picolibc_dir / "libos" / "semihost" / "machine" / "wind" / "wind_socket.c"
        multi3_source = picolibc_dir / "libc" / "machine" / "wind" / "multi3.c"
        needs_compile = False
        if socket_source.exists() and socket_source.stat().st_mtime > semihost_archive.stat().st_mtime:
            needs_compile = True
        if multi3_source.exists() and multi3_source.stat().st_mtime > libc_archive.stat().st_mtime:
            needs_compile = True
        if needs_compile and (picolibc_build / "build.ninja").exists():
            import build as wdos_build  # noqa: E402
            builder = wdos_build.Builder(work, 4096, 0x4000000)
            meson = builder.ensure_meson_command()
            if meson is not None:
                subprocess.run(
                    [*meson, "compile", "-C", str(picolibc_build)],
                    cwd=root,
                    env=builder.meson_environment(),
                    check=True,
                )

    services = TestServices()
    services.start()
    try:
        clang_base = [
            arguments.clang,
            "--target=riscv64-unknown-elf",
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
        if arguments.clang_resource_dir:
            clang_base.extend(["-resource-dir", arguments.clang_resource_dir])
        def compile_c(source, obj, *, picolibc, defines=()):
            ll = work / f"{obj.stem}.ll"
            asm = work / f"{obj.stem}.s"
            command = [*clang_base, "-D_FILE_OFFSET_BITS=64"] if picolibc else [
                *clang_base,
                "-nostdinc",
                "-I", str(root / "Firmware" / "include"),
                "-I", str(source.parent),
            ]
            if picolibc:
                command.extend([
                    "-I", str(picolibc_dir / "libc" / "include"),
                    "-I", str(picolibc_build),
                ])
            for define in defines:
                command.append(f"-D{define}")
            run([*command, str(source), "-o", str(ll)], root)
            run([arguments.windllc, str(ll), "-o", str(asm)], root)
            run([arguments.windasm, "-c", str(asm), "-o", str(obj)], root)

        network_dir = root / "Firmware" / "Network"
        network_sources = [network_dir / "wind_nic.c"] + sorted(
            path for path in network_dir.glob("net_*.c")
            if path.name not in ("net_demo.c", "internet_demo.c")
        )
        network_objects = []
        for source in network_sources:
            obj = work / f"{source.stem}.rwo"
            compile_c(source, obj, picolibc=False)
            network_objects.append(obj)
        asm_object = work / "wind_net_asm.rwo"
        run([arguments.windasm, "-c", str(network_dir / "wind_net_asm.asm"), "-o", str(asm_object)], root)

        demo_object = work / "picolibc_network_demo.rwo"
        compile_c(
            network_dir / "picolibc_network_demo.c",
            demo_object,
            picolibc=True,
            defines=[f"TEST_UDP_PORT={services.udp_echo_port}", f"TEST_TCP_PORT={services.tcp_echo_port}"],
        )

        image = work / "picolibc_network_demo.img"
        run([
            arguments.windld,
            "-T", str(picolibc_dir / "scripts" / "wind.ld"),
            "-o", str(image),
            "-e", "_start",
            str(picolibc_build / "picocrt" / "crt0-semihost.o"),
            str(demo_object),
            *[str(item) for item in network_objects],
            str(asm_object),
            str(picolibc_build / "libc.a"),
            str(picolibc_build / "libos" / "semihost" / "libsemihost.a"),
            str(picolibc_build / "libos" / "fallback" / "libos-fallback.a"),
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
            "--dns-ip", "127.0.0.1",
            "--dns-port", str(services.dns_port),
            "--port-map", f"tcp:{services.host_tcp_in}:8080",
            "--port-map", f"udp:{services.host_udp_in}:9090",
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
            "--max-steps", "900000000",
        ], root, timeout=90, check=False)
        output = result.stdout + result.stderr
        expected = [
            "PICO NET DEMO",
            "DNS OK",
            "TCP OUT OK",
            "UDP OUT OK",
            "UDP SERVER READY",
            "UDP IN OK",
            "TCP SERVER READY",
            "TCP IN OK",
            "PICO NET DONE",
        ]
        missing = [needle for needle in expected if needle not in output]
        if result.returncode != 0 or missing:
            raise RuntimeError(
                f"picolibc network demo failed (exit {result.returncode}), missing={missing}\n"
                f"flags={services.flags}\n--- output ---\n{output}"
            )
        if not all(services.flags.values()):
            raise RuntimeError(f"host peer checks failed: {services.flags}\n--- output ---\n{output}")
        print(output)
        print("picolibc_network_test: passed")
    finally:
        services.shutdown()


if __name__ == "__main__":
    main()
