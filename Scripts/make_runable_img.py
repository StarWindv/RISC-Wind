"""
make_runable_img.py <app.img> <bootloader.img> <out-dir> [memory_size] [keyboard_firmware.img] [mmio_base]

memory_size defaults to 0x100000 (1 MiB) and may use decimal or 0x-prefixed
syntax. keyboard_firmware.img is optional; when omitted the keyboard controller
runs without firmware. mmio_base is optional; 0 or omitted uses the default
0x10000000, otherwise it must be 0x1000-aligned.

NIC options (config offsets 0x630..0x7A0):
  --nic-backend none|loopback|udp-vnet|nat   (default: nat)
  --mac XX:XX:XX:XX:XX:XX                   (default: 02:00:00:00:00:01)
  --guest-ip A.B.C.D                        (default: 192.168.76.2)
  --gateway-ip A.B.C.D                      (default: 192.168.76.1)
  --netmask A.B.C.D                         (default: 255.255.255.0)
  --dns-ip A.B.C.D --dns-port N             (0 means automatic host DNS / 53)
  --vnet-bind IP:PORT --vnet-peer IP:PORT   (udp-vnet endpoints)
  --port-map PROTO:HOST_PORT:GUEST_PORT[:GUEST_IP]
                                            (repeatable, up to 16 entries)
"""
import argparse
import ipaddress
import pathlib
import struct

NIC_BACKENDS = {"none": 0, "loopback": 1, "udp-vnet": 2, "nat": 3}
PORT_PROTOCOLS = {"tcp": 1, "udp": 2}


def parse_ipv4(value):
    return int(ipaddress.IPv4Address(value))


def parse_mac(value):
    parts = value.split(":")
    if len(parts) != 6:
        raise ValueError("MAC address must be XX:XX:XX:XX:XX:XX")
    mac = 0
    for part in parts:
        octet = int(part, 16)
        if octet < 0 or octet > 255:
            raise ValueError("MAC address octet out of range")
        mac = (mac << 8) | octet
    if mac == 0:
        raise ValueError("MAC address must not be all zero")
    if (mac >> 40) & 1:
        raise ValueError("MAC address must be unicast")
    return mac


def parse_endpoint(value):
    address, port_text = value.rsplit(":", 1)
    port = int(port_text, 10)
    if port < 0 or port > 65535:
        raise ValueError("endpoint port out of range")
    return parse_ipv4(address), port


def parse_port_map(value):
    fields = value.split(":")
    if len(fields) not in (3, 4):
        raise ValueError("port map must be PROTO:HOST_PORT:GUEST_PORT[:GUEST_IP]")
    proto = fields[0].lower()
    if proto not in PORT_PROTOCOLS:
        raise ValueError("port map protocol must be tcp or udp")
    host_port = int(fields[1], 10)
    guest_port = int(fields[2], 10)
    if not (1 <= host_port <= 65535 and 1 <= guest_port <= 65535):
        raise ValueError("port map ports must be in 1..65535")
    guest_ip = parse_ipv4(fields[3]) if len(fields) == 4 else 0
    return PORT_PROTOCOLS[proto], host_port, guest_port, guest_ip


def main():
    parser = argparse.ArgumentParser(add_help=True)
    parser.add_argument("app")
    parser.add_argument("bootloader")
    parser.add_argument("out_dir")
    parser.add_argument("memory_size", nargs="?", default="0x100000")
    parser.add_argument("keyboard_firmware", nargs="?", default="")
    parser.add_argument("mmio_base", nargs="?", default="0")
    parser.add_argument("--nic-backend", choices=NIC_BACKENDS.keys(), default="nat")
    parser.add_argument("--mac", default="02:00:00:00:00:01")
    parser.add_argument("--guest-ip", default="192.168.76.2")
    parser.add_argument("--gateway-ip", default="192.168.76.1")
    parser.add_argument("--netmask", default="255.255.255.0")
    parser.add_argument("--dns-ip", default="0.0.0.0")
    parser.add_argument("--dns-port", type=int, default=0)
    parser.add_argument("--vnet-bind", default="127.0.0.1:0")
    parser.add_argument("--vnet-peer", default="0.0.0.0:0")
    parser.add_argument("--port-map", action="append", default=[])
    arguments = parser.parse_args()

    app_path = pathlib.Path(arguments.app)
    boot_path = pathlib.Path(arguments.bootloader)
    out_dir = pathlib.Path(arguments.out_dir)
    memory_size = int(arguments.memory_size, 0)
    keyboard_firmware_path = pathlib.Path(arguments.keyboard_firmware) if arguments.keyboard_firmware else None
    mmio_base = int(arguments.mmio_base, 0)
    if memory_size <= 0 or memory_size >= 1 << 64:
        raise ValueError("memory_size must be in 1..2^64-1")
    if mmio_base != 0 and (mmio_base % 0x1000 != 0 or mmio_base >= 1 << 64):
        raise ValueError("mmio_base must be 0 or a 0x1000-aligned 64-bit address")
    if not (0 <= arguments.dns_port <= 65535):
        raise ValueError("dns port out of range")

    backend = NIC_BACKENDS[arguments.nic_backend]
    mac = parse_mac(arguments.mac)
    guest_ip = parse_ipv4(arguments.guest_ip)
    gateway_ip = parse_ipv4(arguments.gateway_ip)
    netmask = parse_ipv4(arguments.netmask)
    dns_ip = parse_ipv4(arguments.dns_ip)
    vnet_bind_ip, vnet_bind_port = parse_endpoint(arguments.vnet_bind)
    vnet_peer_ip, vnet_peer_port = parse_endpoint(arguments.vnet_peer)
    if backend == NIC_BACKENDS["udp-vnet"] and vnet_bind_port == 0:
        raise ValueError("udp-vnet requires an explicit --vnet-bind port")

    port_maps = []
    seen = set()
    for text in arguments.port_map:
        entry = parse_port_map(text)
        key = (entry[0], entry[1])
        if key in seen:
            raise ValueError("duplicate port mapping for protocol/host port")
        seen.add(key)
        port_maps.append(entry)
    if len(port_maps) > 16:
        raise ValueError("at most 16 port mappings are supported")

    out_dir.mkdir(parents=True, exist_ok=True)

    cfg = bytearray(2048)
    struct.pack_into("<Q", cfg, 0x000, memory_size)
    struct.pack_into("<Q", cfg, 0x008, 0x200)
    struct.pack_into("<Q", cfg, 0x010, 0x200)
    boot_path_bytes = str(boot_path).encode("utf-8")
    cfg[0x020:0x020 + len(boot_path_bytes)] = boot_path_bytes
    if keyboard_firmware_path is not None:
        keyboard_path_bytes = str(keyboard_firmware_path).encode("utf-8")
        if len(keyboard_path_bytes) >= 512:
            raise ValueError("keyboard firmware path must be shorter than 512 bytes")
        cfg[0x420:0x420 + len(keyboard_path_bytes)] = keyboard_path_bytes
    struct.pack_into("<Q", cfg, 0x620, mmio_base)
    struct.pack_into("<Q", cfg, 0x630, backend)
    struct.pack_into("<Q", cfg, 0x638, mac)
    struct.pack_into("<Q", cfg, 0x640, guest_ip)
    struct.pack_into("<Q", cfg, 0x648, gateway_ip)
    struct.pack_into("<Q", cfg, 0x650, netmask)
    struct.pack_into("<Q", cfg, 0x658, dns_ip)
    struct.pack_into("<Q", cfg, 0x660, arguments.dns_port)
    struct.pack_into("<Q", cfg, 0x668, vnet_bind_ip)
    struct.pack_into("<Q", cfg, 0x670, vnet_bind_port)
    struct.pack_into("<Q", cfg, 0x678, vnet_peer_ip)
    struct.pack_into("<Q", cfg, 0x680, vnet_peer_port)
    for index, (protocol, host_port, guest_port, mapped_guest_ip) in enumerate(port_maps):
        base = 0x6A0 + index * 16
        struct.pack_into("<B", cfg, base, protocol)
        struct.pack_into("<H", cfg, base + 2, host_port)
        struct.pack_into("<H", cfg, base + 4, guest_port)
        struct.pack_into("<I", cfg, base + 8, mapped_guest_ip)

    block_size = 4096
    app_bytes = app_path.read_bytes()
    data_blocks = max(1, (len(app_bytes) + block_size - 1) // block_size)
    total_blocks = data_blocks + 1
    metadata = bytearray(block_size)
    struct.pack_into("<QIIQQQ", metadata, 0,
                     0x445353444E495752, 1, block_size,
                     total_blocks, 1, data_blocks)
    disk = bytearray(total_blocks * block_size)
    disk[:block_size] = metadata
    disk[block_size:block_size + len(app_bytes)] = app_bytes

    (out_dir / "config.bin").write_bytes(cfg)
    (out_dir / "ssd.img").write_bytes(disk)


if __name__ == "__main__":
    main()
