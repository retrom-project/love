#ifndef LOVE_RETROM_LUAJIT_COMPAT_H
#define LOVE_RETROM_LUAJIT_COMPAT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <lua.h>

/*
 * Register LuaJIT-compatible Lua 5.1 API shims in the given Lua state:
 *   - bit (full LuaBitOp 1.0.2 API, both _G.bit and package.preload["bit"])
 *   - ffi (cffi-lua 0.2.4, package.preload["ffi"])
 *   - table.new / table.clear (package.preload["table.new"], ["table.clear"])
 *   - jit compat stub (_G.jit, package.preload["jit"], package.preload["jit.opt"])
 */
void retrom_register_luajit_compat(lua_State *L);

#ifdef __cplusplus
}
#endif

#endif /* LOVE_RETROM_LUAJIT_COMPAT_H */
