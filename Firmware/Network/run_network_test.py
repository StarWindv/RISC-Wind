"""Build and run the bare-metal network demo against the NAT backend."""
import argparse
import pathlib
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time


def run(command, cwd, timeout=120, check=True):
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    if check and result.returncode != 0:
        raise RuntimeError(
            f"command failed ({result.returncode}): {' '.join(map(str, command))}\n"
            f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}"
        )
    return result


def free_port(socket_type):
    sock = socket.socket(socket.AF_INET, socket_type)
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


class TestServices:
    def __init__(self):
        self.stop = threading.Event()
        self.flags = {
            "udp_echo_used": False,
            "tcp_echo_used": False,
            "inbound_udp_ok": False,
            "inbound_tcp_ok": False,
        }
        self.threads = []

        self.dns_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.dns_socket.bind(("127.0.0.1", 0))
        self.dns_socket.settimeout(0.2)
        self.dns_port = self.dns_socket.getsockname()[1]

        self.udp_echo = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp_echo.bind(("127.0.0.1", 0))
        self.udp_echo.settimeout(0.2)
        self.udp_echo_port = self.udp_echo.getsockname()[1]

        self.tcp_echo_listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.tcp_echo_listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.tcp_echo_listener.bind(("127.0.0.1", 0))
        self.tcp_echo_listener.listen(4)
        self.tcp_echo_listener.settimeout(0.2)
        self.tcp_echo_port = self.tcp_echo_listener.getsockname()[1]

        self.host_udp_in = free_port(socket.SOCK_DGRAM)
        self.host_tcp_in = free_port(socket.SOCK_STREAM)

    def start(self):
        for target in (
            self.dns_thread,
            self.udp_echo_thread,
            self.tcp_echo_thread,
            self.inbound_udp_thread,
            self.inbound_tcp_thread,
        ):
            thread = threading.Thread(target=target, daemon=True)
            thread.start()
            self.threads.append(thread)

    def dns_thread(self):
        while not self.stop.is_set():
            try:
                data, address = self.dns_socket.recvfrom(2048)
            except (socket.timeout, OSError):
                continue
            if len(data) < 12:
                continue
            identifier = data[0:2]
            offset = 12
            while offset < len(data) and data[offset] != 0:
                offset += 1 + data[offset]
            offset += 1
            if offset + 4 > len(data):
                continue
            question = data[12:offset + 4]
            header = identifier + struct.pack(">HHHHH", 0x8180, 1, 1, 0, 0)
            answer = b"\xC0\x0C" + struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_aton("127.0.0.1")
            response = header + question + answer
            try:
                self.dns_socket.sendto(response, address)
            except OSError:
                pass

    def udp_echo_thread(self):
        while not self.stop.is_set():
            try:
                data, address = self.udp_echo.recvfrom(2048)
            except (socket.timeout, OSError):
                continue
            if data in (b"udp-out", b"wdos-udp", b"pico-udp", b"lua-udp"):
                self.flags["udp_echo_used"] = True
            try:
                self.udp_echo.sendto(data, address)
            except OSError:
                pass

    def tcp_echo_thread(self):
        while not self.stop.is_set():
            try:
                client, _ = self.tcp_echo_listener.accept()
            except (socket.timeout, OSError):
                continue
            client.settimeout(0.2)
            try:
                while not self.stop.is_set():
                    try:
                        data = client.recv(4096)
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    if not data:
                        break
                    if data in (b"tcp-out", b"wdos-tcp", b"pico-tcp", b"lua-tcp\n"):
                        self.flags["tcp_echo_used"] = True
                    client.sendall(data)
            finally:
                client.close()

    def inbound_udp_thread(self):
        client = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        target = ("127.0.0.1", self.host_udp_in)
        client.settimeout(0.15)
        while not self.stop.is_set():
            try:
                client.sendto(b"udp-in", target)
                data, _ = client.recvfrom(256)
                if data == b"udp-in":
                    self.flags["inbound_udp_ok"] = True
                    break
            except (socket.timeout, OSError):
                pass
        client.close()

    def inbound_tcp_thread(self):
        while not self.stop.is_set():
            client = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            client.settimeout(5.0)
            try:
                client.connect(("127.0.0.1", self.host_tcp_in))
                client.sendall(b"tcp-in")
                data = b""
                while len(data) < 6:
                    chunk = client.recv(64)
                    if not chunk:
                        break
                    data += chunk
                if data == b"tcp-in":
                    self.flags["inbound_tcp_ok"] = True
                    client.close()
                    break
            except OSError:
                pass
            finally:
                try:
                    client.close()
                except OSError:
                    pass
            time.sleep(0.05)

    def shutdown(self):
        self.stop.set()
        for thread in self.threads:
            thread.join(timeout=2.0)
        for sock in (self.dns_socket, self.udp_echo, self.tcp_echo_listener):
            try:
                sock.close()
            except OSError:
                pass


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
    work = root / ".temp" / "network_demo_test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    guest_udp_port = 9090
    guest_tcp_port = 8080
    dns_name = "test.wind"
    services = TestServices()
    services.start()
    try:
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
        definitions = [
            f'-DTEST_DNS_NAME="{dns_name}"',
            f"-DTEST_UDP_PORT={services.udp_echo_port}",
            f"-DTEST_TCP_PORT={services.tcp_echo_port}",
            f"-DTEST_GUEST_UDP_PORT={guest_udp_port}",
            f"-DTEST_GUEST_TCP_PORT={guest_tcp_port}",
        ]
        objects = []
        network_dir = root / "Firmware" / "Network"
        library_sources = [network_dir / "wind_nic.c"] + sorted(
            path for path in network_dir.glob("net_*.c") if path.name != "net_demo.c"
        )
        for source in library_sources + [network_dir / "net_demo.c"]:
            is_entry = source.name == "net_demo.c"
            stem = source.stem
            ll = work / f"{stem}.ll"
            asm = work / f"{stem}.s"
            obj = work / f"{stem}.rwo"
            run([*clang_base, *definitions, str(source), "-o", str(ll)], root)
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

        image = work / "net_demo.img"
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
            "--mac", "02:00:00:00:00:01",
            "--guest-ip", "192.168.76.2",
            "--gateway-ip", "192.168.76.1",
            "--netmask", "255.255.255.0",
            "--dns-ip", "127.0.0.1",
            "--dns-port", str(services.dns_port),
            "--port-map", f"udp:{services.host_udp_in}:{guest_udp_port}",
            "--port-map", f"tcp:{services.host_tcp_in}:{guest_tcp_port}",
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
            "--max-steps", "400000000",
        ], root, timeout=90, check=False)
        output = result.stdout + result.stderr
        expected = [
            "DHCP OK",
            "ARP OK",
            "PING OK",
            "DNS OK",
            "UDP OUT OK",
            "TCP OUT OK",
            "UDP SERVER READY",
            "UDP IN OK",
            "TCP SERVER READY",
            "TCP IN OK",
            "NET DONE",
        ]
        missing = [needle for needle in expected if needle not in output]
        if result.returncode != 0 or missing:
            raise RuntimeError(
                f"network demo failed (exit {result.returncode}), missing={missing}\n"
                f"flags={services.flags}\n--- output ---\n{output}"
            )
        time.sleep(0.1)
        if not all(services.flags.values()):
            raise RuntimeError(
                f"host peer checks failed: {services.flags}\n--- output ---\n{output}"
            )
        print("network_demo_test: passed")
    finally:
        services.shutdown()


if __name__ == "__main__":
    main()
