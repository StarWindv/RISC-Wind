"""Build wdos + a picolibc probe and verify the filesystem/time API."""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3] / "Firmware" / "Network"))
from run_network_test import run  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--clang", required=True)
    parser.add_argument("--clang-resource-dir", default="")
    parser.add_argument("--windllc", required=True)
    parser.add_argument("--windasm", required=True)
    parser.add_argument("--windld", required=True)
    parser.add_argument("--emulator", required=True)
    parser.add_argument("--wdos-mkimage", required=True)
    parser.add_argument("--wdos-put", required=True)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "wdos_fs_api_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    environment = dict(os.environ)
    environment["WIND_CLANG"] = arguments.clang
    environment["WIND_LLVM_WINDLLC"] = arguments.windllc
    environment["WIND_WINDASM"] = arguments.windasm
    environment["WIND_WINDLD"] = arguments.windld
    environment["WDOS_MKIMAGE"] = arguments.wdos_mkimage
    environment["WIND_EMULATOR"] = arguments.emulator
    if arguments.clang_resource_dir:
        environment["WIND_CLANG_RESOURCE_DIR"] = arguments.clang_resource_dir

    build = subprocess.run(
        [
            sys.executable,
            str(root / "Examples" / "wdos" / "build.py"),
            "--out", str(work),
            "--volume-blocks", "4096",
            "--skip-toolchain",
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

    os.environ.update({
        "WIND_CLANG": arguments.clang,
        "WIND_LLVM_WINDLLC": arguments.windllc,
        "WIND_WINDASM": arguments.windasm,
        "WIND_WINDLD": arguments.windld,
        "WDOS_MKIMAGE": arguments.wdos_mkimage,
        "WIND_EMULATOR": arguments.emulator,
    })
    if arguments.clang_resource_dir:
        os.environ["WIND_CLANG_RESOURCE_DIR"] = arguments.clang_resource_dir
    sys.path.insert(0, str(root / "Examples" / "wdos"))
    import build as wdos_build  # noqa: E402

    builder = wdos_build.Builder(work, 4096, 0x4000000)
    source = root / "Examples" / "wdos" / "tests" / "fs_api_program.c"
    probe_object = work / "fs_api_probe.rwo"
    builder.compile_wind_c(source, probe_object)
    image = work / "fs_api_probe.img"
    builder.link_picolibc_image(image, [probe_object])

    ssd_path = work / "run" / "ssd.img"
    config_path = work / "run" / "config.bin"
    run([arguments.wdos_put, str(ssd_path), str(image), "/fs_api_probe.img"], root)

    session = work / "session.txt"
    session.write_text("run /fs_api_probe.img\nexit\n", encoding="utf-8")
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
    if run_result.returncode != 0 or "FSAPI OK" not in output or "FSAPI FAIL" in output:
        raise RuntimeError(
            f"wdos filesystem API test failed (exit {run_result.returncode})\n"
            f"--- output ---\n{output}"
        )
    print(output)
    print("wdos_fs_api_test: passed")


if __name__ == "__main__":
    main()
