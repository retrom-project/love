#!/usr/bin/env python3
"""Patch lua-5.1.5 src/luaconf.h to match LuaJIT 2.1 / Lua 5.2+ long-string
lexer behavior (disable Lua 5.0 LUA_COMPAT_LSTR advisory error on `[[` inside
`[[...]]` long strings/comments).
"""
import pathlib
import sys


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_lua51.py <lua51-source-dir>", file=sys.stderr)
        return 2
    luaconf = pathlib.Path(sys.argv[1]) / "src" / "luaconf.h"
    text = luaconf.read_text(encoding="utf-8")
    old = "#define LUA_COMPAT_LSTR\t\t1"
    new = "/* #undef LUA_COMPAT_LSTR (match LuaJIT / Lua 5.2+ long-string lexing) */"
    if new in text:
        return 0
    if old not in text:
        raise SystemExit(f"expected LUA_COMPAT_LSTR definition not found in {luaconf}")
    luaconf.write_text(text.replace(old, new, 1), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
