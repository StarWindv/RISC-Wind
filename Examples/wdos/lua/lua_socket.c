/*
 * LuaSocket-compatible subset for wdos, built on the wdos picolibc POSIX
 * socket layer (which forwards to the wdos network syscalls).
 *
 * Supported API:
 *   local socket = require("socket")
 *   socket.tcp()/tcp4(), socket.udp()/udp4(), socket.connect(host, port),
 *   socket.bind(host, port), socket.gettime(), socket.dns.toip(host),
 *   socket.dns.gethostname()
 *   tcp:connect/bind/listen/accept/send/receive/close/settimeout/shutdown/
 *        getpeername/getsockname
 *   udp:bind/setpeername/send/sendto/receive/receivefrom/close/settimeout/
 *       getsockname/getpeername
 */

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#define TCP_METATABLE "wind.socket.tcp"
#define UDP_METATABLE "wind.socket.udp"

typedef struct LuaSocketHandle {
    int fd;
    int is_udp;
    int connected;
    double timeout;
    char local_ip[16];
    int local_port;
    char peer_ip[16];
    int peer_port;
} LuaSocketHandle;

static void push_error(lua_State *L, const char *message) {
    lua_pushnil(L);
    lua_pushstring(L, message != NULL ? message : "socket error");
}

static void push_errno(lua_State *L) {
    int error = errno;
    const char *text = strerror(error);
    if (text == NULL || *text == '\0') {
        text = "socket error";
    }
    push_error(L, text);
}

static void close_handle(LuaSocketHandle *handle) {
    if (handle != NULL && handle->fd >= 0) {
        close(handle->fd);
        handle->fd = -1;
    }
    if (handle != NULL) {
        handle->connected = 0;
    }
}

static int ensure_fd(lua_State *L, LuaSocketHandle *handle) {
    if (handle->fd >= 0) {
        return 0;
    }
    int type = handle->is_udp ? SOCK_DGRAM : SOCK_STREAM;
    handle->fd = socket(AF_INET, type, 0);
    if (handle->fd < 0) {
        push_errno(L);
        return -1;
    }
    return 0;
}

static int parse_port(lua_State *L, int index) {
    lua_Integer port = luaL_checkinteger(L, index);
    if (port < 0 || port > 65535) {
        luaL_argerror(L, index, "port out of range");
    }
    return (int)port;
}

static int resolve_target(
    lua_State *L,
    const char *host,
    int port,
    int socktype,
    int passive,
    struct sockaddr_in *output,
    char *error_text,
    size_t error_size
) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = socktype;
    if (passive) {
        hints.ai_flags = AI_PASSIVE;
    }
    const char *node = host;
    if (node != NULL && (node[0] == '\0' || strcmp(node, "*") == 0)) {
        node = NULL;
    }
    struct addrinfo *result = NULL;
    int status = getaddrinfo(node, NULL, &hints, &result);
    if (status != 0 || result == NULL) {
        const char *text = gai_strerror(status);
        memcpy(error_text, text != NULL ? text : "resolve failed", error_size - 1);
        error_text[error_size - 1] = '\0';
        if (result != NULL) {
            freeaddrinfo(result);
        }
        return -1;
    }
    memset(output, 0, sizeof(*output));
    memcpy(output, result->ai_addr, sizeof(*output));
    output->sin_port = htons((uint16_t)port);
    freeaddrinfo(result);
    (void)L;
    return 0;
}

static void store_sockaddr(LuaSocketHandle *handle, const struct sockaddr_in *address, int peer) {
    char buffer[16];
    if (inet_ntop(AF_INET, &address->sin_addr, buffer, sizeof(buffer)) == NULL) {
        memcpy(buffer, "0.0.0.0", 8);
    }
    if (peer) {
        memcpy(handle->peer_ip, buffer, sizeof(buffer));
        handle->peer_port = (int)ntohs(address->sin_port);
    } else {
        memcpy(handle->local_ip, buffer, sizeof(buffer));
        handle->local_port = (int)ntohs(address->sin_port);
    }
}

static LuaSocketHandle *push_handle(lua_State *L, const char *metatable, int is_udp) {
    LuaSocketHandle *handle = (LuaSocketHandle *)lua_newuserdatauv(L, sizeof(*handle), 0);
    memset(handle, 0, sizeof(*handle));
    handle->fd = -1;
    handle->is_udp = is_udp;
    handle->timeout = -1.0;
    memcpy(handle->local_ip, "0.0.0.0", 8);
    memcpy(handle->peer_ip, "0.0.0.0", 8);
    luaL_getmetatable(L, metatable);
    lua_setmetatable(L, -2);
    return handle;
}

static int tcp_connect_handle(lua_State *L, LuaSocketHandle *handle, const char *host, int port) {
    if (handle->connected) {
        push_error(L, "already connected");
        return -1;
    }
    struct sockaddr_in target;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_STREAM, 0, &target, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return -1;
    }
    if (ensure_fd(L, handle) < 0) {
        return -1;
    }
    if (connect(handle->fd, (const struct sockaddr *)&target, sizeof(target)) != 0) {
        close_handle(handle);
        push_errno(L);
        return -1;
    }
    store_sockaddr(handle, &target, 1);
    handle->connected = 1;
    return 0;
}

static int lua_tcp_create(lua_State *L) {
    push_handle(L, TCP_METATABLE, 0);
    return 1;
}

static int lua_udp_create(lua_State *L) {
    push_handle(L, UDP_METATABLE, 1);
    return 1;
}

static int lua_tcp_connect(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    const char *host = luaL_checkstring(L, 2);
    int port = parse_port(L, 3);
    if (tcp_connect_handle(L, handle, host, port) < 0) {
        return 2;
    }
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_socket_connect(lua_State *L) {
    const char *host = luaL_checkstring(L, 1);
    int port = parse_port(L, 2);
    LuaSocketHandle *handle = push_handle(L, TCP_METATABLE, 0);
    if (tcp_connect_handle(L, handle, host, port) < 0) {
        return 2;
    }
    return 1;
}

static int lua_tcp_bind(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    const char *host = luaL_optstring(L, 2, "*");
    int port = parse_port(L, 3);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    int reuse = 1;
    setsockopt(handle->fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in local;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_STREAM, 1, &local, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return 2;
    }
    if (bind(handle->fd, (const struct sockaddr *)&local, sizeof(local)) != 0) {
        push_errno(L);
        return 2;
    }
    store_sockaddr(handle, &local, 0);
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_socket_bind(lua_State *L) {
    const char *host = luaL_optstring(L, 1, "*");
    int port = parse_port(L, 2);
    LuaSocketHandle *handle = push_handle(L, TCP_METATABLE, 0);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    int reuse = 1;
    setsockopt(handle->fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in local;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_STREAM, 1, &local, error_text, sizeof(error_text)) < 0) {
        close_handle(handle);
        push_error(L, error_text);
        return 2;
    }
    if (bind(handle->fd, (const struct sockaddr *)&local, sizeof(local)) != 0
        || listen(handle->fd, 32) != 0) {
        close_handle(handle);
        push_errno(L);
        return 2;
    }
    store_sockaddr(handle, &local, 0);
    return 1;
}

static int lua_tcp_listen(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    int backlog = (int)luaL_optinteger(L, 2, 32);
    if (handle->fd < 0) {
        push_error(L, "socket not bound");
        return 2;
    }
    if (listen(handle->fd, backlog) != 0) {
        push_errno(L);
        return 2;
    }
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_tcp_accept(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    if (handle->fd < 0) {
        push_error(L, "socket not listening");
        return 2;
    }
    struct sockaddr_in peer;
    socklen_t peer_length = sizeof(peer);
    memset(&peer, 0, sizeof(peer));
    int client = accept(handle->fd, (struct sockaddr *)&peer, &peer_length);
    if (client < 0) {
        push_errno(L);
        return 2;
    }
    LuaSocketHandle *child = push_handle(L, TCP_METATABLE, 0);
    child->fd = client;
    child->connected = 1;
    store_sockaddr(child, &peer, 1);
    return 1;
}

static int lua_tcp_send(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    size_t length = 0;
    const char *data = luaL_checklstring(L, 2, &length);
    size_t first = (size_t)luaL_optinteger(L, 3, 1);
    size_t last = (size_t)luaL_optinteger(L, 4, (lua_Integer)length);
    if (first < 1) {
        first = 1;
    }
    if (last > length) {
        last = length;
    }
    if (first > last + 1 || first > length + 1) {
        luaL_argerror(L, 3, "invalid slice");
    }
    if (handle->fd < 0) {
        push_error(L, "closed");
        return 2;
    }
    size_t offset = first - 1;
    size_t end = last;
    while (offset < end) {
        ssize_t sent = send(handle->fd, data + offset, end - offset, 0);
        if (sent <= 0) {
            lua_pushnil(L);
            lua_pushstring(L, strerror(errno));
            lua_pushinteger(L, (lua_Integer)offset);
            return 3;
        }
        offset += (size_t)sent;
    }
    lua_pushinteger(L, (lua_Integer)last);
    return 1;
}

static int tcp_receive_line(lua_State *L, LuaSocketHandle *handle) {
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    char character = 0;
    for (;;) {
        ssize_t received = recv(handle->fd, &character, 1, 0);
        if (received < 0) {
            luaL_pushresult(&buffer);
            lua_pushnil(L);
            lua_insert(L, -2);
            lua_pushstring(L, strerror(errno));
            lua_insert(L, -2);
            return 3;
        }
        if (received == 0) {
            luaL_pushresult(&buffer);
            lua_pushnil(L);
            lua_insert(L, -2);
            lua_pushstring(L, "closed");
            lua_insert(L, -2);
            return 3;
        }
        if (character == '\n') {
            break;
        }
        luaL_addchar(&buffer, character);
    }
    luaL_pushresult(&buffer);
    size_t length = 0;
    const char *text = lua_tolstring(L, -1, &length);
    if (length > 0 && text[length - 1] == '\r') {
        lua_pushlstring(L, text, length - 1);
        lua_remove(L, -2);
    }
    return 1;
}

static int tcp_receive_all(lua_State *L, LuaSocketHandle *handle) {
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    char chunk[512];
    for (;;) {
        ssize_t received = recv(handle->fd, chunk, sizeof(chunk), 0);
        if (received < 0) {
            luaL_pushresult(&buffer);
            lua_pushnil(L);
            lua_insert(L, -2);
            lua_pushstring(L, strerror(errno));
            lua_insert(L, -2);
            return 3;
        }
        if (received == 0) {
            luaL_pushresult(&buffer);
            return 1;
        }
        luaL_addlstring(&buffer, chunk, (size_t)received);
    }
}

static int tcp_receive_exact(lua_State *L, LuaSocketHandle *handle, size_t wanted) {
    if (wanted == 0) {
        lua_pushliteral(L, "");
        return 1;
    }
    char *buffer = (char *)malloc(wanted);
    if (buffer == NULL) {
        push_error(L, "out of memory");
        return 2;
    }
    size_t total = 0;
    while (total < wanted) {
        ssize_t received = recv(handle->fd, buffer + total, wanted - total, 0);
        if (received < 0) {
            lua_pushnil(L);
            lua_pushstring(L, strerror(errno));
            lua_pushlstring(L, buffer, total);
            free(buffer);
            return 3;
        }
        if (received == 0) {
            lua_pushnil(L);
            lua_pushstring(L, "closed");
            lua_pushlstring(L, buffer, total);
            free(buffer);
            return 3;
        }
        total += (size_t)received;
    }
    lua_pushlstring(L, buffer, total);
    free(buffer);
    return 1;
}

static int lua_tcp_receive(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    if (handle->fd < 0) {
        push_error(L, "closed");
        return 2;
    }
    if (lua_type(L, 2) == LUA_TNUMBER) {
        lua_Integer count = luaL_checkinteger(L, 2);
        if (count < 0) {
            luaL_argerror(L, 2, "invalid byte count");
        }
        return tcp_receive_exact(L, handle, (size_t)count);
    }
    const char *pattern = luaL_optstring(L, 2, "*l");
    if (strcmp(pattern, "*l") == 0) {
        return tcp_receive_line(L, handle);
    }
    if (strcmp(pattern, "*a") == 0) {
        return tcp_receive_all(L, handle);
    }
    push_error(L, "unsupported receive pattern");
    return 2;
}

static int lua_tcp_close(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    close_handle(handle);
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_tcp_settimeout(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    if (lua_isnoneornil(L, 2)) {
        handle->timeout = -1.0;
    } else {
        handle->timeout = luaL_checknumber(L, 2);
    }
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_tcp_shutdown(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    const char *mode = luaL_optstring(L, 2, "both");
    if (handle->fd < 0) {
        push_error(L, "closed");
        return 2;
    }
    if (strcmp(mode, "both") == 0) {
        close_handle(handle);
        lua_pushinteger(L, 1);
        return 1;
    }
    if (strcmp(mode, "send") == 0 || strcmp(mode, "receive") == 0) {
        lua_pushinteger(L, 1);
        return 1;
    }
    luaL_argerror(L, 2, "invalid shutdown mode");
    return 0;
}

static int lua_push_peer(lua_State *L, LuaSocketHandle *handle, int peer) {
    const char *ip = peer ? handle->peer_ip : handle->local_ip;
    int port = peer ? handle->peer_port : handle->local_port;
    if (peer && handle->fd < 0) {
        push_error(L, "not connected");
        return 2;
    }
    lua_pushstring(L, ip);
    lua_pushinteger(L, port);
    return 2;
}

static int lua_tcp_getpeername(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    return lua_push_peer(L, handle, 1);
}

static int lua_tcp_getsockname(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    return lua_push_peer(L, handle, 0);
}

static int lua_udp_bind(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    const char *host = luaL_optstring(L, 2, "*");
    int port = parse_port(L, 3);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    int reuse = 1;
    setsockopt(handle->fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in local;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_DGRAM, 1, &local, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return 2;
    }
    if (bind(handle->fd, (const struct sockaddr *)&local, sizeof(local)) != 0) {
        push_errno(L);
        return 2;
    }
    store_sockaddr(handle, &local, 0);
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_udp_setpeername(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    const char *host = luaL_checkstring(L, 2);
    int port = parse_port(L, 3);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    struct sockaddr_in target;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_DGRAM, 0, &target, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return 2;
    }
    if (connect(handle->fd, (const struct sockaddr *)&target, sizeof(target)) != 0) {
        push_errno(L);
        return 2;
    }
    store_sockaddr(handle, &target, 1);
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_udp_send(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    size_t length = 0;
    const char *data = luaL_checklstring(L, 2, &length);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    ssize_t sent = send(handle->fd, data, length, 0);
    if (sent < 0) {
        push_errno(L);
        return 2;
    }
    lua_pushinteger(L, (lua_Integer)sent);
    return 1;
}

static int lua_udp_sendto(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    size_t length = 0;
    const char *data = luaL_checklstring(L, 2, &length);
    const char *host = luaL_checkstring(L, 3);
    int port = parse_port(L, 4);
    if (ensure_fd(L, handle) < 0) {
        return 2;
    }
    struct sockaddr_in target;
    char error_text[128];
    if (resolve_target(L, host, port, SOCK_DGRAM, 0, &target, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return 2;
    }
    ssize_t sent = sendto(
        handle->fd,
        data,
        length,
        0,
        (const struct sockaddr *)&target,
        sizeof(target)
    );
    if (sent < 0) {
        push_errno(L);
        return 2;
    }
    lua_pushinteger(L, (lua_Integer)sent);
    return 1;
}

static ssize_t udp_receive_into(lua_State *L, LuaSocketHandle *handle, struct sockaddr_in *source) {
    if (handle->fd < 0) {
        lua_pushnil(L);
        lua_pushstring(L, "closed");
        return -1;
    }
    size_t capacity = 65536;
    char *buffer = (char *)malloc(capacity);
    if (buffer == NULL) {
        lua_pushnil(L);
        lua_pushstring(L, "out of memory");
        return -1;
    }
    socklen_t source_length = sizeof(*source);
    memset(source, 0, sizeof(*source));
    ssize_t received = recvfrom(
        handle->fd,
        buffer,
        capacity,
        0,
        (struct sockaddr *)source,
        &source_length
    );
    if (received < 0) {
        free(buffer);
        lua_pushnil(L);
        lua_pushstring(L, strerror(errno));
        return -1;
    }
    lua_pushlstring(L, buffer, (size_t)received);
    free(buffer);
    return received;
}

static int lua_udp_receive(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    struct sockaddr_in source;
    if (udp_receive_into(L, handle, &source) < 0) {
        return 2;
    }
    return 1;
}

static int lua_udp_receivefrom(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    struct sockaddr_in source;
    if (udp_receive_into(L, handle, &source) < 0) {
        return 2;
    }
    char ip[16];
    if (inet_ntop(AF_INET, &source.sin_addr, ip, sizeof(ip)) == NULL) {
        memcpy(ip, "0.0.0.0", 8);
    }
    lua_pushstring(L, ip);
    lua_pushinteger(L, (int)ntohs(source.sin_port));
    return 3;
}

static int lua_udp_close(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    close_handle(handle);
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_udp_settimeout(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    if (lua_isnoneornil(L, 2)) {
        handle->timeout = -1.0;
    } else {
        handle->timeout = luaL_checknumber(L, 2);
    }
    lua_pushinteger(L, 1);
    return 1;
}

static int lua_udp_getpeername(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    return lua_push_peer(L, handle, 1);
}

static int lua_udp_getsockname(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    return lua_push_peer(L, handle, 0);
}

static int lua_socket_gc(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, TCP_METATABLE);
    close_handle(handle);
    return 0;
}

static int lua_udp_gc(lua_State *L) {
    LuaSocketHandle *handle = (LuaSocketHandle *)luaL_checkudata(L, 1, UDP_METATABLE);
    close_handle(handle);
    return 0;
}

static int lua_socket_gettime(lua_State *L) {
    struct timeval now;
    if (gettimeofday(&now, NULL) != 0) {
        push_errno(L);
        return 2;
    }
    lua_pushnumber(L, (lua_Number)now.tv_sec + (lua_Number)now.tv_usec / 1000000.0);
    return 1;
}

static int lua_dns_toip(lua_State *L) {
    const char *host = luaL_checkstring(L, 1);
    struct sockaddr_in address;
    char error_text[128];
    if (resolve_target(L, host, 0, SOCK_STREAM, 0, &address, error_text, sizeof(error_text)) < 0) {
        push_error(L, error_text);
        return 2;
    }
    char ip[16];
    if (inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip)) == NULL) {
        push_error(L, "address conversion failed");
        return 2;
    }
    lua_pushstring(L, ip);
    return 1;
}

static int lua_dns_gethostname(lua_State *L) {
    lua_pushliteral(L, "wdos");
    return 1;
}

static const luaL_Reg tcp_methods[] = {
    { "connect", lua_tcp_connect },
    { "bind", lua_tcp_bind },
    { "listen", lua_tcp_listen },
    { "accept", lua_tcp_accept },
    { "send", lua_tcp_send },
    { "receive", lua_tcp_receive },
    { "close", lua_tcp_close },
    { "settimeout", lua_tcp_settimeout },
    { "shutdown", lua_tcp_shutdown },
    { "getpeername", lua_tcp_getpeername },
    { "getsockname", lua_tcp_getsockname },
    { "__gc", lua_socket_gc },
    { NULL, NULL }
};

static const luaL_Reg udp_methods[] = {
    { "bind", lua_udp_bind },
    { "setsockname", lua_udp_bind },
    { "setpeername", lua_udp_setpeername },
    { "send", lua_udp_send },
    { "sendto", lua_udp_sendto },
    { "receive", lua_udp_receive },
    { "receivefrom", lua_udp_receivefrom },
    { "close", lua_udp_close },
    { "settimeout", lua_udp_settimeout },
    { "getpeername", lua_udp_getpeername },
    { "getsockname", lua_udp_getsockname },
    { "__gc", lua_udp_gc },
    { NULL, NULL }
};

static const luaL_Reg dns_functions[] = {
    { "toip", lua_dns_toip },
    { "gethostname", lua_dns_gethostname },
    { NULL, NULL }
};

static const luaL_Reg socket_functions[] = {
    { "tcp", lua_tcp_create },
    { "tcp4", lua_tcp_create },
    { "udp", lua_udp_create },
    { "udp4", lua_udp_create },
    { "connect", lua_socket_connect },
    { "bind", lua_socket_bind },
    { "gettime", lua_socket_gettime },
    { NULL, NULL }
};

static void create_metatable(lua_State *L, const char *name, const luaL_Reg *methods) {
    luaL_newmetatable(L, name);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_setfuncs(L, methods, 0);
    lua_pop(L, 1);
}

int luaopen_wind_socket(lua_State *L) {
    create_metatable(L, TCP_METATABLE, tcp_methods);
    create_metatable(L, UDP_METATABLE, udp_methods);
    luaL_newlib(L, socket_functions);
    lua_pushliteral(L, "LuaSocket 3.0-rc1 (Wind)");
    lua_setfield(L, -2, "_VERSION");
    lua_newtable(L);
    luaL_setfuncs(L, dns_functions, 0);
    lua_setfield(L, -2, "dns");
    return 1;
}
