"""Build the Lua image for wdos with our socket module linked in."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LUA_DIR = ROOT / ".repos" / "lua"
LUA_PORT_DIR = Path(__file__).resolve().parent / "lua"


def build_lua(builder):
    if not LUA_DIR.exists():
        raise SystemExit("wdos build: .repos/lua is missing; Lua cannot be built")
    source = LUA_DIR / "onelua.c"
    if not source.exists():
        raise SystemExit("wdos build: .repos/lua/onelua.c is missing")
    core_output = builder.toolchain_dir / "lua_core.rwo"
    builder.compile_wind_c(
        source,
        core_output,
        extra_flags=[
            "-DLUA_USE_JUMPTABLE=0",
            "-DMAKE_LIB",
            "-DluaL_openselectedlibs=luaL_openselectedlibs_stock",
            "-I", str(LUA_DIR),
        ],
    )
    app_output = builder.toolchain_dir / "lua_app.rwo"
    builder.compile_wind_c(
        LUA_PORT_DIR / "lua_app.c",
        app_output,
        extra_flags=["-I", str(LUA_DIR)],
    )
    socket_output = builder.toolchain_dir / "lua_socket.rwo"
    builder.compile_wind_c(
        LUA_PORT_DIR / "lua_socket.c",
        socket_output,
        extra_flags=["-I", str(LUA_DIR)],
    )
    image = builder.out_dir / "lua.img"
    builder.link_picolibc_image(image, [core_output, app_output, socket_output])
    return image
