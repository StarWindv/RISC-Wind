# Lua 运行时

`build.py` 在存在 `.repos/lua` 时把 `onelua.c` 按通用 ISO C 配置编译为 `/lua.img`:

- 不定义 `LUA_USE_POSIX`/`LUA_USE_LINUX` (wdos 没有进程、动态库和 POSIX 终端接口);
- 使用 `-DLUA_USE_JUMPTABLE=0` 关闭 computed goto (Wind LLVM 后端不支持 `indirectbr` 与 `blockaddr`);
- 使用 `Examples/wdos/libc/wdos_picolibc.ld` 链接; Lua 依赖的软浮点、数学函数、stdio、时间与临时文件接口由
  picolibc 和 wdos 平台层提供; `os.rename` 使用 wdos `rename` syscall, `getentropy`/`clock` 由平台层实现.

`Examples/wdos/build_manifest.json` 中的 `lua` 子模块将 `onelua.c` 以 `-DMAKE_LIB` 编译, 再由 `lua_app.c` 包装 stock `lua.c` 并在
`luaL_openselectedlibs` 中注册内置 `socket` 模块; `Examples/wdos/lua/lua_socket.c` 实现模块本身, 无需修改 `.repos/lua`.
该子模块由 `Examples/wdos/wdos_build/submodules/guest_tool.py` 处理, 默认安装为 `/lua.img`.

```text
wdos:/> run /lua.img -e "print(6 * 7)"
wdos:/> run /lua.img /examples/hello.lua
wdos:/> run /lua.img /lua_test.lua
```

## 标准库与限制

- 标准库 `base`/`coroutine`/`debug`/`io`/`math`/`os`/`package`/`string`/`table`/`utf8` 均可用;
  `require` 按默认路径 `./?.lua` 从当前目录加载 Lua 模块;
- 不支持进程相关功能: `os.execute` 返回错误 (`ENOSYS`), `io.popen` 报错;
  `package.loadlib` 无可加载的动态库; 没有 readline 库, 交互式 REPL 使用 wdos 控制台的行编辑;
- Lua 解释器镜像约 4 MiB, 首次运行需要从 ext2 卷读取全部代码段, 比普通小镜像慢一些.

## `socket` 模块

`/lua.img` 内置 `require("socket")`, 提供 LuaSocket 常用子集:

- `socket.tcp`/`tcp4`/`udp`/`udp4`/`connect`/`bind`/`gettime`, `socket.dns.toip`/`gethostname`;
- TCP: `connect`/`bind`/`listen`/`accept`/`send`/`receive`/`close`/`settimeout`/`shutdown`/`getpeername`/`getsockname`;
- UDP: `bind`/`setsockname`/`setpeername`/`send`/`sendto`/`receive`/`receivefrom`/`close`/`settimeout`;
- `receive` 支持 `"*l"`、`"*a"` 与字节数模式.

完整 API、示例与限制见 [Lua socket 模块](../networking/lua-socket.md).
使用网络需要 `--nic-backend nat`; 测试 `wdos_lua_socket_test` 覆盖 DNS、TCP/UDP 出站与入站.
