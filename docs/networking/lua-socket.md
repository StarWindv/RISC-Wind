# Lua socket 模块

wdos 的 `/lua.img` 内置 `socket` 模块 (`require("socket")`), 实现位于 `Examples/wdos/lua/lua_socket.c`,
无需修改 `.repos/lua`. 模块通过 wdos picolibc 的 POSIX socket 层 (syscall + `resolve` syscall) 访问网络.

## 构建方式

- `.repos/lua/onelua.c` 以 `-DMAKE_LIB` 编译为 `lua_core.rwo`, 并把 `luaL_openselectedlibs` 重命名为
  `luaL_openselectedlibs_stock`;
- `Examples/wdos/lua/lua_app.c` 提供同名替换 `luaL_openselectedlibs`, 在标准库加载后注册 `socket` 到
  `package.loaded`, 再包含 stock `lua.c` 作为 CLI;
- `lua_socket.c` 编译为独立模块对象, 与 `lua_core`/`lua_app` 及 wdos picolibc 平台对象一起链接为 `lua.img`;
- 构建逻辑由 `Examples/wdos/build_manifest.json` 的 `lua` 子模块描述, 由 `build.py` 调用 `Examples/wdos/wdos_build/submodules/guest_tool.py` 执行.

## API

模块表:

| 函数                             | 说明                                        |
|----------------------------------|---------------------------------------------|
| `socket.tcp()` / `socket.tcp4()` | 创建 TCP 对象                               |
| `socket.udp()` / `socket.udp4()` | 创建 UDP 对象                               |
| `socket.connect(host, port)`     | 创建并连接 TCP, 返回客户端对象或 `nil, err` |
| `socket.bind(host, port)`        | 创建、绑定并监听 TCP (backlog 32)           |
| `socket.gettime()`               | 当前 Unix 时间 (秒, 浮点; RTC 支持)         |
| `socket.dns.toip(host)`          | 解析 IPv4 地址, 返回 IP 字符串或 `nil, err` |
| `socket.dns.gethostname()`       | 返回 `"wdos"`                               |

TCP 对象方法:

- `connect(host, port)`, `bind(host, port)`, `listen(backlog)`, `accept()`;
- `send(data [, i [, j]])`: 发送并返回最后写入的索引, 失败返回 `nil, err, partial`;
- `receive([pattern])`: 默认 `"*l"`; 支持 `"*l"` (去掉行尾 `\n` 并去除前置 `\r`)、`"*a"` 与字节数模式;
- `close()`, `settimeout(t)`, `shutdown([mode])`, `getpeername()`, `getsockname()`.

UDP 对象方法:

- `bind(host, port)` / `setsockname(host, port)`, `setpeername(host, port)`;
- `send(data)`, `sendto(data, host, port)`;
- `receive()` 返回数据; `receivefrom()` 返回 `data, ip, port`;
- `close()`, `settimeout(t)`, `getpeername()`, `getsockname()`.

`bind` 的 host 支持 `"*"` (通配地址); `connect`/`sendto`/`socket.dns` 支持主机名解析.

## 示例

```lua
local socket = require("socket")

local tcp = assert(socket.connect("example.com", 80))
assert(tcp:send("GET / HTTP/1.0\r\nHost: example.com\r\n\r\n"))
print(tcp:receive("*l"))
tcp:close()

local udp = socket.udp()
udp:sendto("hello", "127.0.0.1", 9999)
local data, ip, port = udp:receivefrom()
print(data, ip, port)
udp:close()
```

需要 NAT 后端支持 (`config.bin` 中 `nic_backend=3`); 首次 socket 调用自动完成 DHCP.

## 限制

- 仅 IPv4/TCP/UDP; 无 select/poll、TLS、广播/多播选项;
- `settimeout` 记录参数, 但当前 socket 调用仍为阻塞语义;
- `shutdown("both")` 等价关闭, 其他模式仅返回成功, 不做 TCP 半关闭;
- 无 `socket.sleep`/`socket.protect` 等 LuaSocket 辅助接口.

## 测试

`Examples/wdos/tests/run_wdos_lua_socket_test.py` 构建 wdos + `lua.img`, 在 NAT 后端下验证:
RTC 时间、`socket.dns.toip`、TCP 连接/按行接收、UDP 出站及端口映射的 UDP/TCP 入站收发. CTest 名 `wdos_lua_socket_test`.
