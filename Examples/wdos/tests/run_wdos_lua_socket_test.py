"""Build wdos + Lua socket image and run the LuaSocket subset integration test."""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

ROOT_DIR = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT_DIR / "Firmware" / "Network"))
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
    parser.add_argument("--wdos-mkimage", required=True)
    parser.add_argument("--wdos-put", required=True)
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.root).resolve()
    work = root / ".temp" / "wdos_lua_socket_test"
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
        if arguments.clang_resource_dir:
            environment["WIND_CLANG_RESOURCE_DIR"] = arguments.clang_resource_dir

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
        # The argument list above intentionally uses only documented options.
        if build.returncode != 0:
            raise RuntimeError(
                f"wdos build failed ({build.returncode}):\n{build.stdout}\n{build.stderr}"
            )

        os.environ.update({
            "WIND_CLANG": arguments.clang,
            "WIND_LLVM_WINDLLC": arguments.windllc,
            "WIND_WINDASM": arguments.windasm,
            "WIND_WINDLD": arguments.windld,
        })
        if arguments.clang_resource_dir:
            os.environ["WIND_CLANG_RESOURCE_DIR"] = arguments.clang_resource_dir
        sys.path.insert(0, str(root / "Examples" / "wdos"))
        import build as wdos_build  # noqa: E402

        builder = wdos_build.Builder(work, 4096, 0x4000000)
        lua_image = builder.build_lua()

        script = work / "lua_socket_test.lua"
        script.write_text(
            f"""
local socket = require("socket")
print("LUA SOCKET TEST")
print("LUA SOCKET LOADED")
local now = socket.gettime()
assert(type(now) == "number" and now > 1000000000, "rtc time " .. tostring(now))
print("LUA TIME OK")
local ip = assert(socket.dns.toip("test.wind"))
assert(ip == "127.0.0.1", "dns " .. tostring(ip))
print("LUA DNS OK " .. ip)

assert(socket._VERSION ~= nil, "socket version")
local tcp = assert(socket.connect("test.wind", {services.tcp_echo_port}))
local again, again_err = tcp:connect("test.wind", {services.tcp_echo_port})
assert(again == nil and again_err == "already connected", "reconnect guard " .. tostring(again_err))
assert(tcp:send("lua-tcp\\n") == 8)
local line = assert(tcp:receive("*l"))
assert(line == "lua-tcp", "tcp line " .. tostring(line))
local peer_ip, peer_port = tcp:getpeername()
assert(peer_ip == "127.0.0.1" and peer_port == {services.tcp_echo_port}, "peer " .. tostring(peer_ip))
tcp:close()
print("LUA TCP OUT OK")

local udp = socket.udp()
udp:settimeout(2)
assert(udp:sendto("lua-udp", "127.0.0.1", {services.udp_echo_port}) == 7)
local data, from_ip, from_port = udp:receivefrom()
assert(data == "lua-udp", "udp echo " .. tostring(data))
assert(from_ip == "127.0.0.1", "from " .. tostring(from_ip))
udp:close()
print("LUA UDP OUT OK")

local udp_server = socket.udp()
assert(udp_server:bind("*", {guest_udp_port}))
print("LUA UDP SERVER READY")
local message, client_ip, client_port = udp_server:receivefrom()
assert(message == "udp-in", "udp in " .. tostring(message))
assert(udp_server:sendto(message, client_ip, client_port) == 6)
udp_server:close()
print("LUA UDP IN OK")

local tcp_server = assert(socket.bind("*", {guest_tcp_port}))
print("LUA TCP SERVER READY")
local client
local body
while true do
    client = assert(tcp_server:accept())
    body = client:receive(6)
    if body then
        break
    end
    client:close()
end
assert(body == "tcp-in", "tcp in " .. tostring(body))
assert(client:send(body) == 6)
client:close()
tcp_server:close()
print("LUA TCP IN OK")
print("LUA SOCKET DONE")
""".lstrip(),
            encoding="utf-8",
        )

        ssd_path = work / "run" / "ssd.img"
        config_path = work / "run" / "config.bin"
        run([arguments.wdos_put, str(ssd_path), str(lua_image), "/lua.img"], root)
        run([arguments.wdos_put, str(ssd_path), str(script), "/lua_socket_test.lua"], root)

        session = work / "session.txt"
        session.write_text("run /lua.img /lua_socket_test.lua\nexit\n", encoding="utf-8")
        with open(session, "r", encoding="utf-8") as session_file:
            run_result = subprocess.run(
                [
                    arguments.emulator,
                    str(config_path),
                    "--disk", str(ssd_path),
                    "--max-steps", "2000000000",
                ],
                cwd=root,
                stdin=session_file,
                capture_output=True,
                text=True,
                timeout=120,
            )
        output = run_result.stdout + run_result.stderr
        expected = [
            "LUA SOCKET TEST",
            "LUA SOCKET LOADED",
            "LUA TIME OK",
            "LUA DNS OK 127.0.0.1",
            "LUA TCP OUT OK",
            "LUA UDP OUT OK",
            "LUA UDP SERVER READY",
            "LUA UDP IN OK",
            "LUA TCP SERVER READY",
            "LUA TCP IN OK",
            "LUA SOCKET DONE",
        ]
        missing = [needle for needle in expected if needle not in output]
        if run_result.returncode != 0 or missing:
            raise RuntimeError(
                f"wdos Lua socket test failed (exit {run_result.returncode}), missing={missing}\n"
                f"flags={services.flags}\n--- output ---\n{output}"
            )
        if not all(services.flags.values()):
            raise RuntimeError(f"host peer checks failed: {services.flags}\n--- output ---\n{output}")
        print(output)
        print("wdos_lua_socket_test: passed")
    finally:
        services.shutdown()


if __name__ == "__main__":
    main()
