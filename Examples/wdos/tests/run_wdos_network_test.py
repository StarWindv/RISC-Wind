"""Build wdos with the network stack and run the socket/time syscall test program."""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3] / "Firmware" / "Network"))
from run_network_test import TestServices, run  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--clang", required=True)
    parser.add_argument("--windllc", required=True)
    parser.add_argument("--windasm", required=True)
    parser.add_argument("--windld", required=True)
    parser.add_argument("--emulator", required=True)
    parser.add_argument("--wdos-mkimage", required=True)
    parser.add_argument("--wdos-put", required=True)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "wdos_network_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    guest_udp_port = 9090
    guest_tcp_port = 8080
    services = TestServices()
    services.start()
    try:
        environment = dict(os.environ)
        environment["WIND_CLANG"] = arguments.clang
        environment["WIND_LLVM_WINDLLC"] = arguments.windllc
        environment["WIND_WINDASM"] = arguments.windasm
        environment["WIND_WINDLD"] = arguments.windld
        environment["WDOS_MKIMAGE"] = arguments.wdos_mkimage

        build = subprocess.run(
            [
                sys.executable,
                str(root / "Examples" / "wdos" / "build.py"),
                "--out", str(work),
                "--volume-blocks", "4096",
                "--skip-toolchain",
                "--nic-backend", "nat",
                "--nic-mac", "02:00:00:00:00:01",
                "--nat-dns-ip", "127.0.0.1",
                "--nat-dns-port", str(services.dns_port),
                "--port-map", f"udp:{services.host_udp_in}:{guest_udp_port}",
                "--port-map", f"tcp:{services.host_tcp_in}:{guest_tcp_port}",
            ],
            cwd=root,
            env=environment,
            capture_output=True,
            text=True,
        )
        if build.returncode != 0:
            raise RuntimeError(
                f"wdos build failed ({build.returncode}):\n{build.stdout}\n{build.stderr}"
            )

        clang_base = [
            arguments.clang,
            "--target=riscv64-unknown-elf",
            "-nostdinc",
            "-I", str(root / "Firmware" / "include"),
            "-I", str(root / "Examples" / "wdos" / "include"),
            "-D__wind__=1",
            "-D__WIND__=1",
            "-U__SIZEOF_INT128__",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-O2",
            "-S",
            "-emit-llvm",
            f"-DTEST_UDP_PORT={services.udp_echo_port}",
            f"-DTEST_TCP_PORT={services.tcp_echo_port}",
            f"-DTEST_GUEST_UDP_PORT={guest_udp_port}",
            f"-DTEST_GUEST_TCP_PORT={guest_tcp_port}",
        ]
        program_source = root / "Examples" / "wdos" / "tests" / "network_program.c"
        ll = work / "nettest.ll"
        asm = work / "nettest.s"
        program_object = work / "nettest.rwo"
        run([*clang_base, str(program_source), "-o", str(ll)], root)
        run([arguments.windllc, str(ll), "-o", str(asm)], root)
        run([arguments.windasm, "-c", str(asm), "-o", str(program_object)], root)

        crt0 = work / "app_crt0.rwo"
        wind_io = work / "wind_io.rwo"
        syscall_object = work / "program_syscall.rwo"
        run([arguments.windasm, "-c", str(root / "Examples" / "wdos" / "runtime" / "app_crt0.asm"), "-o", str(crt0)], root)
        run([arguments.windasm, "-c", str(root / "Lib" / "wind_io.asm"), "-o", str(wind_io)], root)
        run([arguments.windasm, "-c", str(root / "Examples" / "wdos" / "runtime" / "program_syscall.asm"), "-o", str(syscall_object)], root)
        program_image = work / "nettest.img"
        run([
            arguments.windld,
            "-T", str(root / "Examples" / "wdos" / "app.ld"),
            "-o", str(program_image),
            "-e", "_start",
            str(program_object),
            str(crt0),
            str(wind_io),
            str(syscall_object),
        ], root)

        ssd_path = work / "run" / "ssd.img"
        config_path = work / "run" / "config.bin"
        run([arguments.wdos_put, str(ssd_path), str(program_image), "/nettest.img"], root)

        session = work / "session.txt"
        session.write_text("run /nettest.img\nexit\n", encoding="utf-8")
        with open(session, "r", encoding="utf-8") as session_file:
            run_result = subprocess.run(
                [
                    arguments.emulator,
                    str(config_path),
                    "--disk", str(ssd_path),
                    "--max-steps", "1500000000",
                ],
                cwd=root,
                stdin=session_file,
                capture_output=True,
                text=True,
                timeout=120,
            )
        output = run_result.stdout + run_result.stderr
        expected = [
            "WDOS NET TEST",
            "TIME OK",
            "UDP OUT OK",
            "TCP OUT OK",
            "UDP SERVER READY",
            "UDP IN OK",
            "TCP SERVER READY",
            "TCP IN OK",
            "WDOS NET DONE",
        ]
        missing = [needle for needle in expected if needle not in output]
        if run_result.returncode != 0 or missing:
            raise RuntimeError(
                f"wdos network test failed (exit {run_result.returncode}), missing={missing}\n"
                f"flags={services.flags}\n--- output ---\n{output}"
            )
        time.sleep(0.1)
        if not all(services.flags.values()):
            raise RuntimeError(f"host peer checks failed: {services.flags}\n--- output ---\n{output}")
        print("wdos_network_test: passed")
    finally:
        services.shutdown()


if __name__ == "__main__":
    main()
