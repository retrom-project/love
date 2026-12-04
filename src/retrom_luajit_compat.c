/*
 * Copyright (c) 2026 Retrom Project
 * Licensed under the zlib License (see LICENSE).
 *
 * Generic LuaJIT API compatibility layer for PUC-Rio Lua 5.1 in WebAssembly:
 *   - bit: full LuaBitOp 1.0.2 semantics (tobit, bnot, band, bor, bxor,
 *          lshift, rshift, arshift, rol, ror, bswap, tohex)
 *   - table.new / table.clear
 *   - jit compat table (arch="wasm32", os="Web", status()=false, off/on/flush/opt.start)
 *   - ffi preload via cffi-lua (luaopen_cffi)
 */

#include "retrom_luajit_compat.h"

#include <math.h>
#include <stdint.h>
#include <lauxlib.h>
#include <lualib.h>

#ifdef LOVE_RETROM_CFFI
extern int luaopen_cffi(lua_State *L);
#endif

/* Convert IEEE-754 double to signed 32-bit two's complement (BitOp semantics). */
static int32_t retrom_tobit(lua_State *L, int idx) {
	lua_Number d = luaL_checknumber(L, idx);
	if (!isfinite(d)) {
		return 0;
	}
	/* Reduce modulo 2^32 so values in [-2^52, 2^52] wrap cleanly like BitOp. */
	double rem = fmod(d, 4294967296.0);
	if (rem < 0.0) {
		rem += 4294967296.0;
	}
	uint32_t u = (uint32_t)rem;
	return (int32_t)u;
}

static int bit_tobit(lua_State *L) {
	lua_pushnumber(L, (lua_Number)retrom_tobit(L, 1));
	return 1;
}

static int bit_bnot(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	lua_pushnumber(L, (lua_Number)(int32_t)(~x));
	return 1;
}

static int bit_band(lua_State *L) {
	int n = lua_gettop(L);
	uint32_t acc = (uint32_t)retrom_tobit(L, 1);
	for (int i = 2; i <= n; i++) {
		acc &= (uint32_t)retrom_tobit(L, i);
	}
	lua_pushnumber(L, (lua_Number)(int32_t)acc);
	return 1;
}

static int bit_bor(lua_State *L) {
	int n = lua_gettop(L);
	uint32_t acc = (uint32_t)retrom_tobit(L, 1);
	for (int i = 2; i <= n; i++) {
		acc |= (uint32_t)retrom_tobit(L, i);
	}
	lua_pushnumber(L, (lua_Number)(int32_t)acc);
	return 1;
}

static int bit_bxor(lua_State *L) {
	int n = lua_gettop(L);
	uint32_t acc = (uint32_t)retrom_tobit(L, 1);
	for (int i = 2; i <= n; i++) {
		acc ^= (uint32_t)retrom_tobit(L, i);
	}
	lua_pushnumber(L, (lua_Number)(int32_t)acc);
	return 1;
}

static int bit_lshift(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	uint32_t s = (uint32_t)retrom_tobit(L, 2) & 31u;
	lua_pushnumber(L, (lua_Number)(int32_t)(x << s));
	return 1;
}

static int bit_rshift(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	uint32_t s = (uint32_t)retrom_tobit(L, 2) & 31u;
	lua_pushnumber(L, (lua_Number)(int32_t)(x >> s));
	return 1;
}

static int bit_arshift(lua_State *L) {
	int32_t x = retrom_tobit(L, 1);
	uint32_t s = (uint32_t)retrom_tobit(L, 2) & 31u;
	int32_t res = (x < 0 && s > 0) ? (int32_t)((((uint32_t)x) >> s) | (~0u << (32u - s)))
	                               : (int32_t)(((uint32_t)x) >> s);
	lua_pushnumber(L, (lua_Number)res);
	return 1;
}

static int bit_rol(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	uint32_t s = (uint32_t)retrom_tobit(L, 2) & 31u;
	uint32_t res = s ? ((x << s) | (x >> (32u - s))) : x;
	lua_pushnumber(L, (lua_Number)(int32_t)res);
	return 1;
}

static int bit_ror(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	uint32_t s = (uint32_t)retrom_tobit(L, 2) & 31u;
	uint32_t res = s ? ((x >> s) | (x << (32u - s))) : x;
	lua_pushnumber(L, (lua_Number)(int32_t)res);
	return 1;
}

static int bit_bswap(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	uint32_t res = ((x & 0x000000FFu) << 24) |
	               ((x & 0x0000FF00u) << 8) |
	               ((x & 0x00FF0000u) >> 8) |
	               ((x & 0xFF000000u) >> 24);
	lua_pushnumber(L, (lua_Number)(int32_t)res);
	return 1;
}

static int bit_tohex(lua_State *L) {
	uint32_t x = (uint32_t)retrom_tobit(L, 1);
	int32_t n = lua_isnoneornil(L, 2) ? 8 : retrom_tobit(L, 2);
	const char *digits = "0123456789abcdef";
	if (n < 0) {
		n = -n;
		digits = "0123456789ABCDEF";
	}
	if (n > 8) {
		n = 8;
	}
	char buf[8];
	for (int i = n - 1; i >= 0; i--) {
		buf[i] = digits[x & 0xFu];
		x >>= 4;
	}
	lua_pushlstring(L, buf, (size_t)n);
	return 1;
}

static const luaL_Reg kBitFuncs[] = {
	{ "tobit",   bit_tobit },
	{ "bnot",    bit_bnot },
	{ "band",    bit_band },
	{ "bor",     bit_bor },
	{ "bxor",    bit_bxor },
	{ "lshift",  bit_lshift },
	{ "rshift",  bit_rshift },
	{ "arshift", bit_arshift },
	{ "rol",     bit_rol },
	{ "ror",     bit_ror },
	{ "bswap",   bit_bswap },
	{ "tohex",   bit_tohex },
	{ NULL, NULL }
};

static int luaopen_retrom_bit(lua_State *L) {
	luaL_register(L, "bit", kBitFuncs);
	return 1;
}

static int l_table_new(lua_State *L) {
	int narr = (int)luaL_optinteger(L, 1, 0);
	int nrec = (int)luaL_optinteger(L, 2, 0);
	if (narr < 0) narr = 0;
	if (nrec < 0) nrec = 0;
	lua_createtable(L, narr, nrec);
	return 1;
}

static int l_table_clear(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	lua_pushnil(L);
	while (lua_next(L, 1) != 0) {
		lua_pop(L, 1);        /* pop value, keep key */
		lua_pushvalue(L, -1); /* dup key */
		lua_pushnil(L);
		lua_rawset(L, 1);     /* t[key] = nil */
	}
	return 0;
}

static int luaopen_retrom_table_new(lua_State *L) {
	lua_pushcfunction(L, l_table_new);
	return 1;
}

static int luaopen_retrom_table_clear(lua_State *L) {
	lua_pushcfunction(L, l_table_clear);
	return 1;
}

static int l_jit_noop(lua_State *L) {
	(void)L;
	return 0;
}

static int l_jit_status(lua_State *L) {
	lua_pushboolean(L, 0);
	return 1;
}

static int luaopen_retrom_jit_opt(lua_State *L) {
	lua_newtable(L);
	lua_pushcfunction(L, l_jit_noop);
	lua_setfield(L, -2, "start");
	return 1;
}

static int luaopen_retrom_jit(lua_State *L) {
	lua_getglobal(L, "jit");
	if (lua_istable(L, -1)) {
		return 1;
	}
	lua_pop(L, 1);

	lua_newtable(L);
	lua_pushliteral(L, "Lua 5.1 (WebAssembly)");
	lua_setfield(L, -2, "version");
	lua_pushinteger(L, 0);
	lua_setfield(L, -2, "version_num");
	lua_pushliteral(L, "Web");
	lua_setfield(L, -2, "os");
	lua_pushliteral(L, "wasm32");
	lua_setfield(L, -2, "arch");
	lua_pushcfunction(L, l_jit_status);
	lua_setfield(L, -2, "status");
	lua_pushcfunction(L, l_jit_noop);
	lua_setfield(L, -2, "off");
	lua_pushcfunction(L, l_jit_noop);
	lua_setfield(L, -2, "on");
	lua_pushcfunction(L, l_jit_noop);
	lua_setfield(L, -2, "flush");
	luaopen_retrom_jit_opt(L);
	lua_setfield(L, -2, "opt");

	lua_pushvalue(L, -1);
	lua_setglobal(L, "jit");
	return 1;
}

static void register_preload(lua_State *L, const char *name, lua_CFunction fn) {
	lua_getglobal(L, "package");
	if (!lua_istable(L, -1)) {
		lua_pop(L, 1);
		return;
	}
	lua_getfield(L, -1, "preload");
	if (lua_istable(L, -1)) {
		lua_pushcfunction(L, fn);
		lua_setfield(L, -2, name);
	}
	lua_pop(L, 2);
}

void retrom_register_luajit_compat(lua_State *L) {
	/* bit: global + preload */
	luaopen_retrom_bit(L);
	lua_pop(L, 1);
	register_preload(L, "bit", luaopen_retrom_bit);

	/* table.new & table.clear: preloads (and table fields if missing) */
	register_preload(L, "table.new", luaopen_retrom_table_new);
	register_preload(L, "table.clear", luaopen_retrom_table_clear);
	lua_getglobal(L, "table");
	if (lua_istable(L, -1)) {
		lua_getfield(L, -1, "new");
		if (lua_isnil(L, -1)) {
			lua_pushcfunction(L, l_table_new);
			lua_setfield(L, -3, "new");
		}
		lua_pop(L, 1);

		lua_getfield(L, -1, "clear");
		if (lua_isnil(L, -1)) {
			lua_pushcfunction(L, l_table_clear);
			lua_setfield(L, -3, "clear");
		}
		lua_pop(L, 1);

		lua_getfield(L, -1, "unpack");
		if (lua_isnil(L, -1)) {
			lua_getglobal(L, "unpack");
			if (!lua_isnil(L, -1)) {
				lua_setfield(L, -3, "unpack");
			} else {
				lua_pop(L, 1);
			}
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);

	/* jit + jit.opt compat stub: global + preloads */
	luaopen_retrom_jit(L);
	lua_pop(L, 1);
	register_preload(L, "jit", luaopen_retrom_jit);
	register_preload(L, "jit.opt", luaopen_retrom_jit_opt);

	/* cffi-lua: preload as "ffi" */
#ifdef LOVE_RETROM_CFFI
	register_preload(L, "ffi", luaopen_cffi);
#endif
}
