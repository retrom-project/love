#!/usr/bin/env python3
"""Patch lua-5.1.5 for LuaJIT 2.1 / Lua 5.2+ parity used by LÖVE 12.0:
1. src/luaconf.h: disable Lua 5.0 LUA_COMPAT_LSTR advisory error on nested `[[` inside `[[...]]`.
2. src/lstrlib.c: string.format `%s` auto-tostring (honoring `__tostring`, booleans, nil, width/precision),
   `%q` support for nil/boolean/number, and `%p` pointer formatting.
3. src/lmathlib.c: math.log(x [, base]) optional base argument.
4. src/lbaselib.c: xpcall(f, msgh [, arg1, ...]) forwarding extra arguments.
5. Lua 5.2 `goto` / `::label::` + empty `;` statement + OP_JMP upvalue close
   (`llex.h`, `llex.c`, `lcode.h`, `lcode.c`, `lparser.h`, `lparser.c`, `ldo.c`, `lvm.c`).
6. Transparent LuaJIT bytecode (`\\x1bLJ\\x01` / `\\x1bLJ\\x02`) decompilation hook in `lapi.c` `lua_load`
   via `retrom_ljd2_decompile` (covering main, conf.lua, boot.lua, love.thread, loadstring, load).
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

    # 5a. llex.h: add TK_GOTO and TK_DBCOLON and Dyndata* on LexState
    patch_once(
        src / "llex.h",
        """  /* terminal symbols denoted by reserved words */
  TK_AND = FIRST_RESERVED, TK_BREAK,
  TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR, TK_FUNCTION,
  TK_IF, TK_IN, TK_LOCAL, TK_NIL, TK_NOT, TK_OR, TK_REPEAT,
  TK_RETURN, TK_THEN, TK_TRUE, TK_UNTIL, TK_WHILE,
  /* other terminal symbols */
  TK_CONCAT, TK_DOTS, TK_EQ, TK_GE, TK_LE, TK_NE, TK_NUMBER,
  TK_NAME, TK_STRING, TK_EOS""",
        """  /* terminal symbols denoted by reserved words */
  TK_AND = FIRST_RESERVED, TK_BREAK,
  TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR, TK_FUNCTION,
  TK_GOTO, TK_IF, TK_IN, TK_LOCAL, TK_NIL, TK_NOT, TK_OR, TK_REPEAT,
  TK_RETURN, TK_THEN, TK_TRUE, TK_UNTIL, TK_WHILE,
  /* other terminal symbols */
  TK_CONCAT, TK_DOTS, TK_EQ, TK_GE, TK_LE, TK_NE, TK_DBCOLON, TK_NUMBER,
  TK_NAME, TK_STRING, TK_EOS""",
        "llex.h RESERVED tokens",
    )
    patch_once(
        src / "llex.h",
        """  Mbuffer *buff;  /* buffer for tokens */
  TString *source;  /* current source name */""",
        """  Mbuffer *buff;  /* buffer for tokens */
  struct Dyndata *dyd;  /* dynamic structures used by the parser */
  TString *source;  /* current source name */""",
        "llex.h Dyndata field",
    )

    # 5b. llex.c: add "goto" and "::" tokens
    patch_once(
        src / "llex.c",
        """    "end", "false", "for", "function", "if",
    "in", "local", "nil", "not", "or", "repeat",
    "return", "then", "true", "until", "while",
    "..", "...", "==", ">=", "<=", "~=",
    "<number>", "<name>", "<string>", "<eof>",""",
        """    "end", "false", "for", "function", "goto", "if",
    "in", "local", "nil", "not", "or", "repeat",
    "return", "then", "true", "until", "while",
    "..", "...", "==", ">=", "<=", "~=", "::",
    "<number>", "<name>", "<string>", "<eof>",""",
        "llex.c luaX_tokens",
    )
    patch_once(
        src / "llex.c",
        """      case '~': {
        next(ls);
        if (ls->current != '=') return '~';
        else { next(ls); return TK_NE; }
      }""",
        """      case '~': {
        next(ls);
        if (ls->current != '=') return '~';
        else { next(ls); return TK_NE; }
      }
      case ':': {
        next(ls);
        if (ls->current != ':') return ':';
        else { next(ls); return TK_DBCOLON; }
      }""",
        "llex.c TK_DBCOLON",
    )

    # 5c. lvm.c: OP_JMP closes upvalues when A > 0 (Lua 5.2 semantics for goto)
    patch_once(
        src / "lvm.c",
        """      case OP_JMP: {
        dojump(L, pc, GETARG_sBx(i));
        continue;
      }""",
        """      case OP_JMP: {
        int a = GETARG_A(i);
        if (a > 0) luaF_close(L, base + a - 1);
        dojump(L, pc, GETARG_sBx(i));
        continue;
      }""",
        "lvm.c OP_JMP close",
    )

    # 5d. lcode.h + lcode.c: luaK_patchclose
    patch_once(
        src / "lcode.h",
        "LUAI_FUNC void luaK_patchlist (FuncState *fs, int list, int target);",
        "LUAI_FUNC void luaK_patchlist (FuncState *fs, int list, int target);\nLUAI_FUNC void luaK_patchclose (FuncState *fs, int list, int level);",
        "lcode.h luaK_patchclose",
    )
    patch_once(
        src / "lcode.c",
        """void luaK_patchlist (FuncState *fs, int list, int target) {""",
        """void luaK_patchclose (FuncState *fs, int list, int level) {
  level++;  /* argument is +1 to reserve 0 as non-op */
  while (list != NO_JUMP) {
    int next = getjump(fs, list);
    lua_assert(GET_OPCODE(fs->f->code[list]) == OP_JMP &&
               (GETARG_A(fs->f->code[list]) == 0 ||
                GETARG_A(fs->f->code[list]) >= level));
    SETARG_A(fs->f->code[list], level);
    list = next;
  }
}

void luaK_patchlist (FuncState *fs, int list, int target) {""",
        "lcode.c luaK_patchclose",
    )

    # 5e. lparser.h: Labeldesc, Labellist, Dyndata, updated luaY_parser signature
    patch_once(
        src / "lparser.h",
        """struct BlockCnt;  /* defined in lparser.c */""",
        """/* description of pending goto statements and label statements */
typedef struct Labeldesc {
  TString *name;  /* label identifier */
  int pc;  /* position in code */
  int line;  /* line where it appeared */
  lu_byte nactvar;  /* local level where it appears in current block */
} Labeldesc;

typedef struct Labellist {
  Labeldesc *arr;  /* array */
  int n;  /* number of entries in use */
  int size;  /* array size */
} Labellist;

typedef struct Dyndata {
  Labellist gt;  /* list of pending gotos */
  Labellist label;  /* list of active labels */
} Dyndata;

struct BlockCnt;  /* defined in lparser.c */""",
        "lparser.h Dyndata types",
    )
    patch_once(
        src / "lparser.h",
        """LUAI_FUNC Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff,
                                            const char *name);""",
        """LUAI_FUNC Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff,
                                            Dyndata *dyd, const char *name);""",
        "lparser.h luaY_parser signature",
    )

    # 5f. ldo.c: hold Dyndata in SParser and free it cleanly after luaD_pcall
    patch_once(
        src / "ldo.c",
        """struct SParser {  /* data to `f_parser' */
  ZIO *z;
  Mbuffer buff;  /* buffer to be used by the scanner */
  const char *name;
};

static void f_parser (lua_State *L, void *ud) {
  int i;
  Proto *tf;
  Closure *cl;
  struct SParser *p = cast(struct SParser *, ud);
  int c = luaZ_lookahead(p->z);
  luaC_checkGC(L);
  tf = ((c == LUA_SIGNATURE[0]) ? luaU_undump : luaY_parser)(L, p->z,
                                                             &p->buff, p->name);
  cl = luaF_newLclosure(L, tf->nups, hvalue(gt(L)));
  cl->l.p = tf;
  for (i = 0; i < tf->nups; i++)  /* initialize eventual upvalues */
    cl->l.upvals[i] = luaF_newupval(L);
  setclvalue(L, L->top, cl);
  incr_top(L);
}


int luaD_protectedparser (lua_State *L, ZIO *z, const char *name) {
  struct SParser p;
  int status;
  p.z = z; p.name = name;
  luaZ_initbuffer(L, &p.buff);
  status = luaD_pcall(L, f_parser, &p, savestack(L, L->top), L->errfunc);
  luaZ_freebuffer(L, &p.buff);
  return status;
}""",
        """struct SParser {  /* data to `f_parser' */
  ZIO *z;
  Mbuffer buff;  /* buffer to be used by the scanner */
  Dyndata dyd;  /* dynamic structures used by the parser */
  const char *name;
};

static void f_parser (lua_State *L, void *ud) {
  int i;
  Proto *tf;
  Closure *cl;
  struct SParser *p = cast(struct SParser *, ud);
  int c = luaZ_lookahead(p->z);
  luaC_checkGC(L);
  tf = (c == LUA_SIGNATURE[0])
    ? luaU_undump(L, p->z, &p->buff, p->name)
    : luaY_parser(L, p->z, &p->buff, &p->dyd, p->name);
  cl = luaF_newLclosure(L, tf->nups, hvalue(gt(L)));
  cl->l.p = tf;
  for (i = 0; i < tf->nups; i++)  /* initialize eventual upvalues */
    cl->l.upvals[i] = luaF_newupval(L);
  setclvalue(L, L->top, cl);
  incr_top(L);
}


int luaD_protectedparser (lua_State *L, ZIO *z, const char *name) {
  struct SParser p;
  int status;
  p.z = z; p.name = name;
  p.dyd.gt.arr = NULL; p.dyd.gt.n = 0; p.dyd.gt.size = 0;
  p.dyd.label.arr = NULL; p.dyd.label.n = 0; p.dyd.label.size = 0;
  luaZ_initbuffer(L, &p.buff);
  status = luaD_pcall(L, f_parser, &p, savestack(L, L->top), L->errfunc);
  luaZ_freebuffer(L, &p.buff);
  luaM_freearray(L, p.dyd.gt.arr, p.dyd.gt.size, Labeldesc);
  luaM_freearray(L, p.dyd.label.arr, p.dyd.label.size, Labeldesc);
  return status;
}""",
        "ldo.c SParser Dyndata",
    )

    # 5g. lparser.c: BlockCnt fields, label/goto helpers, leaveblock/open_func/close_func, statements
    patch_once(
        src / "lparser.c",
        """typedef struct BlockCnt {
  struct BlockCnt *previous;  /* chain */
  int breaklist;  /* list of jumps out of this loop */
  lu_byte nactvar;  /* # active locals outside the breakable structure */
  lu_byte upval;  /* true if some variable in the block is an upvalue */
  lu_byte isbreakable;  /* true if `block' is a loop */
} BlockCnt;""",
        """typedef struct BlockCnt {
  struct BlockCnt *previous;  /* chain */
  short firstlabel;  /* index of first label in this block */
  short firstgoto;  /* index of first pending goto in this block */
  int breaklist;  /* list of jumps out of this loop */
  lu_byte nactvar;  /* # active locals outside the breakable structure */
  lu_byte upval;  /* true if some variable in the block is an upvalue */
  lu_byte isbreakable;  /* true if `block' is a loop */
} BlockCnt;""",
        "lparser.c BlockCnt",
    )
    patch_once(
        src / "lparser.c",
        """static void enterblock (FuncState *fs, BlockCnt *bl, lu_byte isbreakable) {
  bl->breaklist = NO_JUMP;
  bl->isbreakable = isbreakable;
  bl->nactvar = fs->nactvar;
  bl->upval = 0;
  bl->previous = fs->bl;
  fs->bl = bl;
  lua_assert(fs->freereg == fs->nactvar);
}


static void leaveblock (FuncState *fs) {
  BlockCnt *bl = fs->bl;
  fs->bl = bl->previous;
  removevars(fs->ls, bl->nactvar);
  if (bl->upval)
    luaK_codeABC(fs, OP_CLOSE, bl->nactvar, 0, 0);
  /* a block either controls scope or breaks (never both) */
  lua_assert(!bl->isbreakable || !bl->upval);
  lua_assert(bl->nactvar == fs->nactvar);
  fs->freereg = fs->nactvar;  /* free registers */
  luaK_patchtohere(fs, bl->breaklist);
}""",
        """static void undefgoto (LexState *ls, Labeldesc *gt) {
  const char *msg = luaO_pushfstring(ls->L,
    "no visible label " LUA_QS " for <goto> at line %d", getstr(gt->name), gt->line);
  luaX_lexerror(ls, msg, 0);
}

static void closegoto (LexState *ls, int g, Labeldesc *label) {
  int i;
  FuncState *fs = ls->fs;
  Labellist *gl = &ls->dyd->gt;
  Labeldesc *gt = &gl->arr[g];
  lua_assert(gt->name == label->name);
  if (gt->nactvar < label->nactvar) {
    TString *vname = getlocvar(fs, gt->nactvar).varname;
    const char *msg = luaO_pushfstring(ls->L,
      "<goto %s> at line %d jumps into the scope of local " LUA_QS,
      getstr(gt->name), gt->line, getstr(vname));
    luaX_lexerror(ls, msg, 0);
  }
  luaK_patchlist(fs, gt->pc, label->pc);
  for (i = g; i < gl->n - 1; i++)
    gl->arr[i] = gl->arr[i + 1];
  gl->n--;
}

static int findlabel (LexState *ls, int g) {
  int i;
  BlockCnt *bl = ls->fs->bl;
  Dyndata *dyd = ls->dyd;
  Labeldesc *gt = &dyd->gt.arr[g];
  for (i = bl->firstlabel; i < dyd->label.n; i++) {
    Labeldesc *lb = &dyd->label.arr[i];
    if (lb->name == gt->name) {
      if (gt->nactvar > lb->nactvar &&
          (bl->upval || dyd->label.n > bl->firstlabel))
        luaK_patchclose(ls->fs, gt->pc, lb->nactvar);
      closegoto(ls, g, lb);
      return 1;
    }
  }
  return 0;
}

static int newlabelentry (LexState *ls, Labellist *l, TString *name, int line, int pc) {
  int n = l->n;
  luaM_growvector(ls->L, l->arr, n, l->size, Labeldesc, SHRT_MAX, "labels/gotos");
  l->arr[n].name = name;
  l->arr[n].line = line;
  l->arr[n].nactvar = ls->fs->nactvar;
  l->arr[n].pc = pc;
  l->n = n + 1;
  return n;
}

static void findgotos (LexState *ls, Labeldesc *lb) {
  Labellist *gl = &ls->dyd->gt;
  int i = ls->fs->bl->firstgoto;
  while (i < gl->n) {
    if (gl->arr[i].name == lb->name)
      closegoto(ls, i, lb);
    else
      i++;
  }
}

static void movegotosout (FuncState *fs, BlockCnt *bl) {
  int i = bl->firstgoto;
  Labellist *gl = &fs->ls->dyd->gt;
  while (i < gl->n) {
    Labeldesc *gt = &gl->arr[i];
    if (gt->nactvar > bl->nactvar) {
      if (bl->upval)
        luaK_patchclose(fs, gt->pc, bl->nactvar);
      gt->nactvar = bl->nactvar;
    }
    if (!findlabel(fs->ls, i))
      i++;
  }
}

static void checkrepeated (FuncState *fs, Labellist *ll, TString *label) {
  int i;
  for (i = fs->bl->firstlabel; i < ll->n; i++) {
    if (label == ll->arr[i].name) {
      const char *msg = luaO_pushfstring(fs->L,
        "label " LUA_QS " already defined on line %d", getstr(label), ll->arr[i].line);
      luaX_lexerror(fs->ls, msg, 0);
    }
  }
}

static void enterblock (FuncState *fs, BlockCnt *bl, lu_byte isbreakable) {
  bl->breaklist = NO_JUMP;
  bl->isbreakable = isbreakable;
  bl->nactvar = fs->nactvar;
  bl->upval = 0;
  bl->firstlabel = cast(short, fs->ls->dyd->label.n);
  bl->firstgoto = cast(short, fs->ls->dyd->gt.n);
  bl->previous = fs->bl;
  fs->bl = bl;
  lua_assert(fs->freereg == fs->nactvar);
}


static void leaveblock (FuncState *fs) {
  BlockCnt *bl = fs->bl;
  LexState *ls = fs->ls;
  if (bl->previous && bl->upval) {
    int j = luaK_jump(fs);
    luaK_patchclose(fs, j, bl->nactvar);
    luaK_patchtohere(fs, j);
  }
  fs->bl = bl->previous;
  removevars(ls, bl->nactvar);
  if (bl->upval && !bl->previous)
    luaK_codeABC(fs, OP_CLOSE, bl->nactvar, 0, 0);
  /* a block either controls scope or breaks (never both) */
  lua_assert(!bl->isbreakable || !bl->upval);
  lua_assert(bl->nactvar == fs->nactvar);
  fs->freereg = fs->nactvar;  /* free registers */
  ls->dyd->label.n = bl->firstlabel;  /* remove local labels */
  if (bl->previous)
    movegotosout(fs, bl);
  else if (bl->firstgoto < ls->dyd->gt.n)
    undefgoto(ls, &ls->dyd->gt.arr[bl->firstgoto]);
  luaK_patchtohere(fs, bl->breaklist);
}""",
        "lparser.c enterblock/leaveblock + goto helpers",
    )
    patch_once(
        src / "lparser.c",
        """static void open_func (LexState *ls, FuncState *fs) {
  lua_State *L = ls->L;""",
        """static void open_func (LexState *ls, FuncState *fs, BlockCnt *bl) {
  lua_State *L = ls->L;""",
        "lparser.c open_func signature",
    )
    patch_once(
        src / "lparser.c",
        """  setptvalue2s(L, L->top, f);
  incr_top(L);
}


static void close_func (LexState *ls) {
  lua_State *L = ls->L;
  FuncState *fs = ls->fs;
  Proto *f = fs->f;
  removevars(ls, 0);
  luaK_ret(fs, 0, 0);  /* final return */""",
        """  setptvalue2s(L, L->top, f);
  incr_top(L);
  enterblock(fs, bl, 0);
}


static void close_func (LexState *ls) {
  lua_State *L = ls->L;
  FuncState *fs = ls->fs;
  Proto *f = fs->f;
  luaK_ret(fs, 0, 0);  /* final return */
  leaveblock(fs);""",
        "lparser.c open_func/close_func root block",
    )
    patch_once(
        src / "lparser.c",
        """Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff, const char *name) {
  struct LexState lexstate;
  struct FuncState funcstate;
  lexstate.buff = buff;
  luaX_setinput(L, &lexstate, z, luaS_new(L, name));
  open_func(&lexstate, &funcstate);""",
        """Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff, Dyndata *dyd, const char *name) {
  struct LexState lexstate;
  struct FuncState funcstate;
  BlockCnt bl;
  lexstate.buff = buff;
  lexstate.dyd = dyd;
  luaX_setinput(L, &lexstate, z, luaS_new(L, name));
  open_func(&lexstate, &funcstate, &bl);""",
        "lparser.c luaY_parser",
    )
    patch_once(
        src / "lparser.c",
        """  FuncState new_fs;
  open_func(ls, &new_fs);""",
        """  FuncState new_fs;
  BlockCnt bl;
  open_func(ls, &new_fs, &bl);""",
        "lparser.c body open_func",
    )
    patch_once(
        src / "lparser.c",
        """static void breakstat (LexState *ls) {""",
        """static void gotostat (LexState *ls, int pc) {
  int line = ls->linenumber;
  TString *label = str_checkname(ls);
  int g = newlabelentry(ls, &ls->dyd->gt, label, line, pc);
  findlabel(ls, g);
}

static void skipnoopstat (LexState *ls) {
  while (ls->t.token == ';' || ls->t.token == TK_DBCOLON)
    statement(ls);
}

static void labelstat (LexState *ls, TString *label, int line) {
  FuncState *fs = ls->fs;
  Labellist *ll = &ls->dyd->label;
  int l;
  checkrepeated(fs, ll, label);
  checknext(ls, TK_DBCOLON);
  l = newlabelentry(ls, ll, label, line, luaK_getlabel(fs));
  skipnoopstat(ls);
  if (ls->t.token != TK_UNTIL && block_follow(ls->t.token)) {
    ll->arr[l].nactvar = fs->bl->nactvar;
  }
  findgotos(ls, &ll->arr[l]);
}

static void breakstat (LexState *ls) {""",
        "lparser.c gotostat/labelstat",
    )
    patch_once(
        src / "lparser.c",
        """static void chunk (LexState *ls);
static void expr (LexState *ls, expdesc *v);""",
        """static void chunk (LexState *ls);
static int statement (LexState *ls);
static int block_follow (int token);
static void expr (LexState *ls, expdesc *v);""",
        "lparser.c forward decls",
    )
    patch_once(
        src / "lparser.c",
        """    case TK_BREAK: {  /* stat -> breakstat */
      luaX_next(ls);  /* skip BREAK */
      breakstat(ls);
      return 1;  /* must be last statement */
    }
    default: {""",
        """    case ';': {  /* stat -> ';' (empty statement) */
      luaX_next(ls);
      return 0;
    }
    case TK_DBCOLON: {  /* stat -> label */
      luaX_next(ls);  /* skip :: */
      labelstat(ls, str_checkname(ls), line);
      return 0;
    }
    case TK_GOTO: {  /* stat -> goto */
      luaX_next(ls);  /* skip GOTO */
      gotostat(ls, luaK_jump(ls->fs));
      return 0;
    }
    case TK_BREAK: {  /* stat -> breakstat */
      luaX_next(ls);  /* skip BREAK */
      breakstat(ls);
      return 1;  /* must be last statement */
    }
    default: {""",
        "lparser.c statement cases",
    )

    # 6. lapi.c: intercept \x1bLJ\x01 and \x1bLJ\x02 in lua_load via retrom_ljd2_decompile
    patch_once(
        src / "lapi.c",
        """LUA_API int lua_load (lua_State *L, lua_Reader reader, void *data,
                      const char *chunkname) {
  ZIO z;
  int status;
  lua_lock(L);
  if (!chunkname) chunkname = "?";
  luaZ_init(L, &z, reader, data);
  status = luaD_protectedparser(L, &z, chunkname);
  lua_unlock(L);
  return status;
}""",
        """#include <stdlib.h>

extern int retrom_ljd2_decompile(
    const unsigned char *in_data,
    size_t in_len,
    const char *name,
    char **out_buf,
    size_t *out_len,
    char *err_buf,
    size_t err_cap);

typedef struct RetromReplayReader {
  const char *head;
  size_t head_len;
  int head_sent;
  lua_Reader orig_reader;
  void *orig_data;
} RetromReplayReader;

static const char *retrom_replay_read (lua_State *L, void *ud, size_t *sz) {
  RetromReplayReader *r = (RetromReplayReader *)ud;
  if (!r->head_sent) {
    r->head_sent = 1;
    *sz = r->head_len;
    return r->head;
  }
  return r->orig_reader(L, r->orig_data, sz);
}

typedef struct RetromMemReader {
  const char *buf;
  size_t len;
  int sent;
} RetromMemReader;

static const char *retrom_mem_read (lua_State *L, void *ud, size_t *sz) {
  RetromMemReader *r = (RetromMemReader *)ud;
  (void)L;
  if (r->sent) {
    *sz = 0;
    return NULL;
  }
  r->sent = 1;
  *sz = r->len;
  return r->buf;
}

LUA_API int lua_load (lua_State *L, lua_Reader reader, void *data,
                      const char *chunkname) {
  ZIO z;
  int status;
  lua_lock(L);
  if (!chunkname) chunkname = "?";
  if (retrom_ljd2_decompile != NULL) {
    size_t first_sz = 0;
    const char *first = reader(L, data, &first_sz);
    while (first != NULL && first_sz == 0) {
      first = reader(L, data, &first_sz);
    }
    if (first == NULL || first_sz == 0) {
      RetromMemReader empty = { "", 0, 1 };
      luaZ_init(L, &z, retrom_mem_read, &empty);
      status = luaD_protectedparser(L, &z, chunkname);
      lua_unlock(L);
      return status;
    }
    if ((unsigned char)first[0] == 0x1B) {
      size_t cap = first_sz < 64 ? 64 : first_sz;
      unsigned char *buf = (unsigned char *)malloc(cap);
      if (buf == NULL) {
        lua_pushliteral(L, "not enough memory");
        lua_unlock(L);
        return LUA_ERRMEM;
      }
      size_t total = first_sz;
      memcpy(buf, first, first_sz);
      /* Read at least 4 bytes to inspect signature: \\x1bLJ\\x01 or \\x1bLJ\\x02 */
      while (total < 4) {
        size_t nsz = 0;
        const char *nxt = reader(L, data, &nsz);
        if (nxt == NULL || nsz == 0) break;
        if (total + nsz > cap) {
          size_t ncap = cap * 2;
          while (ncap < total + nsz) ncap *= 2;
          unsigned char *nb = (unsigned char *)realloc(buf, ncap);
          if (!nb) {
            free(buf);
            lua_pushliteral(L, "not enough memory");
            lua_unlock(L);
            return LUA_ERRMEM;
          }
          buf = nb;
          cap = ncap;
        }
        memcpy(buf + total, nxt, nsz);
        total += nsz;
      }
      if (total >= 4 && buf[0] == 0x1B && buf[1] == 'L' && buf[2] == 'J' &&
          (buf[3] == 1 || buf[3] == 2)) {
        for (;;) {
          size_t nsz = 0;
          const char *nxt = reader(L, data, &nsz);
          if (nxt == NULL || nsz == 0) break;
          if (total + nsz > cap) {
            size_t ncap = cap * 2;
            while (ncap < total + nsz) ncap *= 2;
            unsigned char *nb = (unsigned char *)realloc(buf, ncap);
            if (!nb) {
              free(buf);
              lua_pushliteral(L, "not enough memory");
              lua_unlock(L);
              return LUA_ERRMEM;
            }
            buf = nb;
            cap = ncap;
          }
          memcpy(buf + total, nxt, nsz);
          total += nsz;
        }
        char *decompiled = NULL;
        size_t decompiled_len = 0;
        char err_buf[256] = {0};
        int rc = retrom_ljd2_decompile(buf, total, chunkname, &decompiled, &decompiled_len, err_buf, sizeof(err_buf));
        free(buf);
        if (rc != 0 || decompiled == NULL) {
          if (decompiled) free(decompiled);
          lua_pushstring(L, err_buf[0] ? err_buf : "failed to decompile LuaJIT bytecode");
          lua_unlock(L);
          return LUA_ERRSYNTAX;
        }
        RetromMemReader mr = { decompiled, decompiled_len, 0 };
        luaZ_init(L, &z, retrom_mem_read, &mr);
        status = luaD_protectedparser(L, &z, chunkname);
        free(decompiled);
        lua_unlock(L);
        return status;
      }
      RetromReplayReader rr = { (const char *)buf, total, 0, reader, data };
      luaZ_init(L, &z, retrom_replay_read, &rr);
      status = luaD_protectedparser(L, &z, chunkname);
      free(buf);
      lua_unlock(L);
      return status;
    }
    RetromReplayReader rr = { first, first_sz, 0, reader, data };
    luaZ_init(L, &z, retrom_replay_read, &rr);
    status = luaD_protectedparser(L, &z, chunkname);
    lua_unlock(L);
    return status;
  }
  luaZ_init(L, &z, reader, data);
  status = luaD_protectedparser(L, &z, chunkname);
  lua_unlock(L);
  return status;
}""",
        "lapi.c lua_load ljd2 hook",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
