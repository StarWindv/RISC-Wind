"""Shared helpers for building the guest network stack into the wdos kernel."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NETWORK_DIR = ROOT / "Firmware" / "Network"
RTC_DIR = ROOT / "Firmware" / "RTC"


def include_dirs():
    return [
        ROOT / "Examples" / "wdos" / "kernel",
        ROOT / "Firmware" / "FileSystem",
        ROOT / "Firmware" / "include",
        RTC_DIR,
        NETWORK_DIR,
        ROOT / "Examples" / "wdos" / "include",
    ]


def add_arguments(parser):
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
    parser.add_argument("--nat-dns-ip", default=None)
    parser.add_argument("--nat-dns-port", default=None)
    parser.add_argument("--port-map", action="append", default=[])


def collect_options(arguments):
    options = []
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


def build_kernel_objects(builder):
    objects = []
    sources = [NETWORK_DIR / "wind_nic.c"] + sorted(
        path for path in NETWORK_DIR.glob("net_*.c") if path.name != "net_demo.c"
    )
    for source in sources:
        output = builder.obj_dir / f"{source.stem}.rwo"
        builder.compile_c(source, output)
        objects.append(output)
    for name, source in [
        ("wind_rtc", RTC_DIR / "wind_rtc.asm"),
        ("wind_net_asm", NETWORK_DIR / "wind_net_asm.asm"),
    ]:
        output = builder.obj_dir / f"{name}.rwo"
        builder.assemble(source, output)
        objects.append(output)
    return objects
