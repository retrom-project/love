#!/usr/bin/env python3
"""Patch cffi-lua-0.2.4 src/lib.cc so non-dlfcn static targets (Emscripten)
compile cleanly and allow initializing the default ffi.C namespace while
raising a clean Lua error if ffi.load("<soname>") is called.
"""
import pathlib
import sys


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_cffi_lua.py <cffi-lua-source-dir>", file=sys.stderr)
        return 2
    lib_cc = pathlib.Path(sys.argv[1]) / "src" / "lib.cc"
    text = lib_cc.read_text(encoding="utf-8")
    old = """#else

void load(c_lib *, char const *, lua_State *L, bool) {
    luaL_error(L, "no support for dynamic library loading on this target");
    return nullptr;
}

void close(c_lib *, lua_State *) {
}"""
    new = """#else

void load(c_lib *cl, char const *path, lua_State *L, bool) {
    if (!path) {
        cl->h = nullptr;
        cl->cache = make_cache(L);
        lua::mark_lib(L);
        return;
    }
    luaL_error(L, "no support for dynamic library loading on this target");
}

void close(c_lib *cl, lua_State *L) {
    if (cl->cache != LUA_REFNIL) {
        luaL_unref(L, LUA_REGISTRYINDEX, cl->cache);
        cl->cache = LUA_REFNIL;
    }
    cl->h = nullptr;
}"""
    if new in text:
        return 0
    if old not in text:
        raise SystemExit(f"expected #else block not found in {lib_cc}")
    lib_cc.write_text(text.replace(old, new, 1), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
