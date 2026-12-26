/*
 * Standalone Lua entry point for wdos with the socket module registered.
 *
 * The Lua core and standard libraries are compiled separately from
 * onelua.c with MAKE_LIB and luaL_openselectedlibs renamed to
 * luaL_openselectedlibs_stock.  This wrapper supplies a replacement
 * luaL_openselectedlibs that additionally loads the socket module, then
 * includes Lua's stock lua.c CLI without modifying the Lua repository.
 */

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

extern void luaL_openselectedlibs_stock(lua_State *L, int load, int preload);
extern int luaopen_wind_socket(lua_State *L);

void luaL_openselectedlibs(lua_State *L, int load, int preload) {
    luaL_openselectedlibs_stock(L, load, preload);
    if (load == ~0) {
        luaL_requiref(L, "socket", luaopen_wind_socket, 1);
        lua_pop(L, 1);
    }
}

#include "lua.c"
