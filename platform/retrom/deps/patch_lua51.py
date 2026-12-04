#!/usr/bin/env python3
"""Patch lua-5.1.5 for LuaJIT 2.1 / Lua 5.2+ stdlib & lexer parity used by LÖVE 11.5:
1. src/luaconf.h: disable Lua 5.0 LUA_COMPAT_LSTR advisory error on nested `[[` inside `[[...]]`.
2. src/lstrlib.c: string.format `%s` auto-tostring (honoring `__tostring`, booleans, nil, width/precision),
   `%q` support for nil/boolean/number, and `%p` pointer formatting.
3. src/lmathlib.c: math.log(x [, base]) optional base argument.
4. src/lbaselib.c: xpcall(f, msgh [, arg1, ...]) forwarding extra arguments.
"""
import pathlib
import sys


def patch_once(path: pathlib.Path, old: str, new: str, label: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    if old not in text:
        raise SystemExit(f"expected {label} block not found in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_lua51.py <lua51-source-dir>", file=sys.stderr)
        return 2
    src = pathlib.Path(sys.argv[1]) / "src"

    # 1. Disable LUA_COMPAT_LSTR advisory error on nested [[ inside [[...]]
    patch_once(
        src / "luaconf.h",
        "#define LUA_COMPAT_LSTR\t\t1",
        "/* #undef LUA_COMPAT_LSTR (match LuaJIT / Lua 5.2+ long-string lexing) */",
        "LUA_COMPAT_LSTR",
    )

    # 2a. addquoted: support nil, boolean, and number (LuaJIT 2.1 / Lua 5.2+)
    patch_once(
        src / "lstrlib.c",
        """static void addquoted (lua_State *L, luaL_Buffer *b, int arg) {
  size_t l;
  const char *s = luaL_checklstring(L, arg, &l);""",
        """static const char *str_tolstring (lua_State *L, int idx, size_t *len) {
  if (luaL_callmeta(L, idx, "__tostring")) {
    if (!lua_isstring(L, -1))
      luaL_error(L, "'__tostring' must return a string");
    return lua_tolstring(L, -1, len);
  }
  switch (lua_type(L, idx)) {
    case LUA_TNUMBER:
    case LUA_TSTRING:
      lua_pushvalue(L, idx);
      return lua_tolstring(L, -1, len);
    case LUA_TBOOLEAN:
      lua_pushstring(L, (lua_toboolean(L, idx) ? "true" : "false"));
      return lua_tolstring(L, -1, len);
    case LUA_TNIL:
      lua_pushliteral(L, "nil");
      return lua_tolstring(L, -1, len);
    default:
      lua_pushfstring(L, "%s: %p", luaL_typename(L, idx), lua_topointer(L, idx));
      return lua_tolstring(L, -1, len);
  }
}

static void addquoted (lua_State *L, luaL_Buffer *b, int arg) {
  int t = lua_type(L, arg);
  if (t == LUA_TNIL) {
    luaL_addlstring(b, "nil", 3);
    return;
  }
  if (t == LUA_TBOOLEAN) {
    luaL_addstring(b, lua_toboolean(L, arg) ? "true" : "false");
    return;
  }
  if (t == LUA_TNUMBER) {
    lua_Number n = lua_tonumber(L, arg);
    char numbuf[64];
    if (n != n) {
      luaL_addlstring(b, "(0/0)", 5);
    } else if (n - n != 0.0) {
      luaL_addstring(b, n > 0 ? "(1/0)" : "(-1/0)");
    } else {
      sprintf(numbuf, "%.17g", (double)n);
      luaL_addstring(b, numbuf);
    }
    return;
  }
  {
  size_t l;
  const char *s = luaL_checklstring(L, arg, &l);""",
        "addquoted header",
    )

    patch_once(
        src / "lstrlib.c",
        """    s++;
  }
  luaL_addchar(b, '"');
}

static const char *scanformat""",
        """    s++;
  }
  luaL_addchar(b, '"');
  }
}

static const char *scanformat""",
        "addquoted closing brace",
    )

    # 2b. str_format: %s auto-tostring + %p pointer formatting
    patch_once(
        src / "lstrlib.c",
        """        case 's': {
          size_t l;
          const char *s = luaL_checklstring(L, arg, &l);
          if (!strchr(form, '.') && l >= 100) {
            /* no precision and string is too long to be formatted;
               keep original string */
            lua_pushvalue(L, arg);
            luaL_addvalue(&b);
            continue;  /* skip the `addsize' at the end */
          }
          else {
            sprintf(buff, form, s);
            break;
          }
        }""",
        """        case 'p': {
          const void *p = lua_topointer(L, arg);
          if (p == NULL)
            strcpy(buff, "(null)");
          else
            sprintf(buff, "%p", p);
          break;
        }
        case 's': {
          size_t l;
          const char *s = str_tolstring(L, arg, &l);
          if ((!strchr(form, '.') && l >= 100) || (form[1] == 's' && form[2] == '\\0')) {
            /* plain %s or long string without precision: add pushed string directly */
            luaL_addvalue(&b);
            continue;  /* skip the `addsize' at the end */
          }
          else {
            sprintf(buff, form, s);
            lua_pop(L, 1);  /* pop string pushed by str_tolstring */
            break;
          }
        }""",
        "str_format %s",
    )

    # 3. math.log(x [, base])
    patch_once(
        src / "lmathlib.c",
        """static int math_log (lua_State *L) {
  lua_pushnumber(L, log(luaL_checknumber(L, 1)));
  return 1;
}""",
        """static int math_log (lua_State *L) {
  lua_Number x = luaL_checknumber(L, 1);
  lua_Number res;
  if (lua_isnoneornil(L, 2))
    res = log(x);
  else {
    lua_Number base = luaL_checknumber(L, 2);
    if (base == 10.0)
      res = log10(x);
    else
      res = log(x) / log(base);
  }
  lua_pushnumber(L, res);
  return 1;
}""",
        "math_log",
    )

    # 4. xpcall(f, msgh [, arg1, ...])
    patch_once(
        src / "lbaselib.c",
        """static int luaB_xpcall (lua_State *L) {
  int status;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  lua_insert(L, 1);  /* put error function under function to be called */
  status = lua_pcall(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);  /* return status + all results */
}""",
        """static int luaB_xpcall (lua_State *L) {
  int status;
  int n = lua_gettop(L);
  luaL_argcheck(L, n >= 2, 2, "value expected");
  lua_pushvalue(L, 2);  /* push error function */
  lua_insert(L, 1);     /* put error function at index 1 */
  lua_remove(L, 3);     /* remove original error function slot; args shift to 3..n */
  status = lua_pcall(L, n - 2, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);  /* return status + all results */
}""",
        "luaB_xpcall",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
