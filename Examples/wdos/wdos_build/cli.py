"""CLI entry point for the data-driven wdos build."""
from __future__ import annotations

import argparse
import subprocess
from pathlib import Path

from . import paths
from .builder import Builder
from .manifest import load_manifest, select_submodules, validate_module_files
from .submodules import build_module


def _add_network_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--nic-backend",
        choices=["none", "loopback", "udp-vnet", "nat"],
        default=None,
        help="NIC backend recorded in config.bin",
    )
    parser.add_argument("--nic-mac", default=None, help="NIC MAC address")
    parser.add_argument("--nat-guest-ip", default=None)
    parser.add_argument("--nat-gateway-ip", default=None)
    parser.add_argument("--nat-netmask", default=None)
    parser.add_argument(
        "--nat-dns-ip",
        default=None,
        help="NAT DNS proxy upstream IPv4; omit/0 to use host DNS",
    )
    parser.add_argument(
        "--nat-dns-port",
        default=None,
        help="NAT DNS proxy upstream port; omit/0 for 53",
    )
    parser.add_argument(
        "--port-map",
        action="append",
        default=[],
        help="inbound host->guest mapping proto:host_port:guest_port[:guest_ip]",
    )


def _collect_network_options(arguments: argparse.Namespace) -> list[str]:
    options: list[str] = []
    if arguments.nic_backend is not None:
        options.extend(["--nic-backend", arguments.nic_backend])
    if arguments.nic_mac is not None:
        options.extend(["--nic-mac", arguments.nic_mac])
    for name in ("nat_guest_ip", "nat_gateway_ip", "nat_netmask", "nat_dns_ip", "nat_dns_port"):
        value = getattr(arguments, name)
        if value is not None:
            options.extend(["--" + name.replace("_", "-"), value])
    for mapping in arguments.port_map:
        options.extend(["--port-map", mapping])
    return options


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build the wdos kernel, sample programs, guest toolchain and a bootable SSD image."
    )
    parser.add_argument(
        "--out",
        default=str(paths.ROOT / ".temp" / "wdos"),
        help="output directory",
    )
    parser.add_argument(
        "--volume-blocks",
        type=int,
        default=16384,
        help="ext2 volume size in 4096-byte blocks",
    )
    parser.add_argument(
        "--memory-size",
        type=lambda value: int(value, 0),
        default=0x4000000,
        help="guest memory size in bytes",
    )
    parser.add_argument(
        "--config",
        default=None,
        help="JSON build config overlay (layout overrides and/or submodule selection)",
    )
    parser.add_argument(
        "--skip-toolchain",
        action="store_true",
        help="skip building/staging submodules in the toolchain group",
    )
    _add_network_arguments(parser)
    parser.add_argument("--run", action="store_true", help="run the emulator after building")
    arguments = parser.parse_args(argv)

    manifest = load_manifest(arguments.config)
    selection = select_submodules(manifest, skip_toolchain=arguments.skip_toolchain)
    for group, reason in selection.group_skips.items():
        if group == "toolchain" and arguments.skip_toolchain:
            print("skipping guest toolchain (--skip-toolchain)")
        else:
            print(f"skipping group {group}: {reason}")
    for module_id, reason in selection.skipped:
        if reason.startswith("group 'toolchain'"):
            continue
        print(f"skipping submodule {module_id}: {reason}")

    for module in selection.selected:
        validate_module_files(module)

    out_dir = Path(arguments.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "obj").mkdir(parents=True, exist_ok=True)
    builder = Builder(out_dir, arguments.volume_blocks, arguments.memory_size, manifest=manifest)
    builder.nic_options = _collect_network_options(arguments)

    installs = []
    host: dict[str, Path] = {}
    for module in selection.selected:
        print(f"building {module['id']}...")
        result = build_module(builder, module)
        installs.extend(result.installs)
        for role, output in result.host.items():
            if role in host:
                raise SystemExit(f"wdos build: host output '{role}' produced more than once")
            host[role] = output

    for required_role in ("kernel", "bootloader", "keyboard"):
        if required_role not in host:
            raise SystemExit(
                f"wdos build: selected submodules did not produce required output '{required_role}'"
            )

    print("packing SSD image...")
    config_path, ssd_path = builder.create_image(
        host["kernel"],
        host["bootloader"],
        host["keyboard"],
        installs,
    )
    print(f"done: python Examples/wdos/build.py -> {out_dir}")
    print(f"run:  {builder.emulator} {config_path} --disk {ssd_path}")
    if arguments.run:
        return subprocess.run([builder.emulator, str(config_path), "--disk", str(ssd_path)]).returncode
    return 0
