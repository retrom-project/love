#!/usr/bin/env python3
"""Patch lua-5.1.5 for LuaJIT 2.1 / Lua 5.2+ stdlib, lexer, parser & bytecode loader parity:
1. src/luaconf.h: disable Lua 5.0 LUA_COMPAT_LSTR advisory error on nested `[[` inside `[[...]]`.
2. src/lstrlib.c: string.format `%s` auto-tostring (honoring `__tostring`, booleans, nil, width/precision),
   `%q` support for nil/boolean/number, and `%p` pointer formatting.
3. src/lmathlib.c: math.log(x [, base]) optional base argument.
4. src/lbaselib.c: xpcall(f, msgh [, arg1, ...]) forwarding extra arguments.
5. src/llex.h, src/llex.c, src/lvm.c, src/lcode.h, src/lcode.c, src/lparser.h, src/lparser.c, src/ldo.c:
   - Generic Lua 5.2 `goto` / `::label::` statements (and empty `;` statements) with proper
     upvalue closing via OP_JMP A field (`if (a > 0) luaF_close(L, base + a - 1)`).
   - Transparent LuaJIT bytecode (`\\x1bLJ\\x01` & `\\x1bLJ\\x02`) interception in `f_parser`
     (`luaD_protectedparser`), decompiling in memory via `retrom_decompile_luajit_bytecode`
     and feeding the Lua 5.1 source into `luaY_parser` (while preserving PUC Lua 5.1 `\\x1bLua`
     binary loading via `luaU_undump`).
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

    # 5a. llex.h: TK_GOTO, TK_DBCOLON, Dyndata pointer on LexState
    patch_once(
        src / "llex.h",
        """  TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR, TK_FUNCTION,
  TK_IF, TK_IN, TK_LOCAL, TK_NIL, TK_NOT, TK_OR, TK_REPEAT,
  TK_RETURN, TK_THEN, TK_TRUE, TK_UNTIL, TK_WHILE,
  /* other terminal symbols */
  TK_CONCAT, TK_DOTS, TK_EQ, TK_GE, TK_LE, TK_NE, TK_NUMBER,
  TK_NAME, TK_STRING, TK_EOS""",
        """  TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR, TK_FUNCTION,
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
        "llex.h LexState dyd",
    )

    # 5b. llex.c: "goto", "::", and ':' lexer case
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
        "llex.c TK_DBCOLON case",
    )

    # 5c. lvm.c: OP_JMP closes upvalues when A > 0 (standard Lua 5.1 bytecode has A == 0)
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
        "lvm.c OP_JMP close upvalues",
    )

    # 5d. lcode.h / lcode.c: luaK_patchclose
    patch_once(
        src / "lcode.h",
        "LUAI_FUNC void luaK_patchlist (FuncState *fs, int list, int target);",
        """LUAI_FUNC void luaK_patchlist (FuncState *fs, int list, int target);
LUAI_FUNC void luaK_patchclose (FuncState *fs, int list, int level);""",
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


/* list of labels or gotos */
typedef struct Labellist {
  Labeldesc *arr;  /* array */
  int n;  /* number of entries in use */
  int size;  /* array size */
} Labellist;


/* dynamic structures used by the parser */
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

    # 5f. lparser.c: Lua 5.2 goto / ::label:: support + root BlockCnt per function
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
  int breaklist;  /* list of jumps out of this loop */
  short firstlabel;  /* index of first label in this block */
  short firstgoto;  /* index of first pending goto in this block */
  lu_byte nactvar;  /* # active locals outside the breakable structure */
  lu_byte upval;  /* true if some variable in the block is an upvalue */
  lu_byte isbreakable;  /* true if `block' is a loop */
} BlockCnt;""",
        "lparser.c BlockCnt fields",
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
        """static void semerror (LexState *ls, const char *msg) {
  ls->t.token = 0;  /* remove 'near to' from final message */
  luaX_syntaxerror(ls, msg);
}


static int newlabelentry (LexState *ls, Labellist *l, TString *name,
                          int line, int pc) {
  int n = l->n;
  luaM_growvector(ls->L, l->arr, n, l->size,
                  Labeldesc, SHRT_MAX, "labels/gotos");
  l->arr[n].name = name;
  l->arr[n].line = line;
  l->arr[n].nactvar = ls->fs->nactvar;
  l->arr[n].pc = pc;
  l->n++;
  return n;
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
    semerror(ls, msg);
  }
  luaK_patchlist(fs, gt->pc, label->pc);
  /* remove goto from pending list */
  for (i = g; i < gl->n - 1; i++)
    gl->arr[i] = gl->arr[i + 1];
  gl->n--;
}


static int findlabel (LexState *ls, int g) {
  int i;
  BlockCnt *bl = ls->fs->bl;
  Dyndata *dyd = ls->dyd;
  Labeldesc *gt = &dyd->gt.arr[g];
  /* check labels in current block for a match */
  for (i = bl->firstlabel; i < dyd->label.n; i++) {
    Labeldesc *lb = &dyd->label.arr[i];
    if (lb->name == gt->name) {  /* correct label? */
      if (gt->nactvar > lb->nactvar &&
          (bl->upval || dyd->label.n > bl->firstlabel))
        luaK_patchclose(ls->fs, gt->pc, lb->nactvar);
      closegoto(ls, g, lb);  /* close it */
      return 1;
    }
  }
  return 0;  /* label not found; cannot close goto */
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
  /* correct pending gotos to current block and try to close it
     with visible labels */
  while (i < gl->n) {
    Labeldesc *gt = &gl->arr[i];
    if (gt->nactvar > bl->nactvar) {
      if (bl->upval)
        luaK_patchclose(fs, gt->pc, bl->nactvar);
      gt->nactvar = bl->nactvar;
    }
    if (!findlabel(fs->ls, i))
      i++;  /* move to next one */
  }
}


static void undefgoto (LexState *ls, Labeldesc *gt) {
  const char *msg = luaO_pushfstring(ls->L,
    "no visible label " LUA_QS " for <goto> at line %d",
    getstr(gt->name), gt->line);
  semerror(ls, msg);
}


static void enterblock (FuncState *fs, BlockCnt *bl, lu_byte isbreakable) {
  bl->breaklist = NO_JUMP;
  bl->isbreakable = isbreakable;
  bl->nactvar = fs->nactvar;
  bl->firstlabel = fs->ls->dyd->label.n;
  bl->firstgoto = fs->ls->dyd->gt.n;
  bl->upval = 0;
  bl->previous = fs->bl;
  fs->bl = bl;
  lua_assert(fs->freereg == fs->nactvar);
}


static void leaveblock (FuncState *fs) {
  BlockCnt *bl = fs->bl;
  LexState *ls = fs->ls;
  fs->bl = bl->previous;
  removevars(ls, bl->nactvar);
  if (bl->upval && bl->previous != NULL)
    luaK_codeABC(fs, OP_CLOSE, bl->nactvar, 0, 0);
  /* a block either controls scope or breaks (never both) */
  lua_assert(!bl->isbreakable || !bl->upval);
  lua_assert(bl->nactvar == fs->nactvar);
  fs->freereg = fs->nactvar;  /* free registers */
  ls->dyd->label.n = bl->firstlabel;  /* remove local labels */
  if (bl->previous)  /* inner block? */
    movegotosout(fs, bl);  /* update pending gotos to outer block */
  else if (bl->firstgoto < ls->dyd->gt.n)  /* pending gotos in outer block? */
    undefgoto(ls, &ls->dyd->gt.arr[bl->firstgoto]);  /* error */
  luaK_patchtohere(fs, bl->breaklist);
}""",
        "lparser.c goto/label helpers and enterblock/leaveblock",
    )
    patch_once(
        src / "lparser.c",
        """static void open_func (LexState *ls, FuncState *fs) {""",
        """static void open_func (LexState *ls, FuncState *fs, BlockCnt *bl) {""",
        "lparser.c open_func signature",
    )
    patch_once(
        src / "lparser.c",
        """  fs->nactvar = 0;
  fs->bl = NULL;
  f->source = ls->source;""",
        """  fs->nactvar = 0;
  fs->bl = NULL;
  enterblock(fs, bl, 0);
  f->source = ls->source;""",
        "lparser.c open_func root block",
    )
    patch_once(
        src / "lparser.c",
        """static void close_func (LexState *ls) {
  lua_State *L = ls->L;
  FuncState *fs = ls->fs;
  Proto *f = fs->f;
  removevars(ls, 0);
  luaK_ret(fs, 0, 0);  /* final return */""",
        """static void close_func (LexState *ls) {
  lua_State *L = ls->L;
  FuncState *fs = ls->fs;
  Proto *f = fs->f;
  leaveblock(fs);  /* close root function block and resolve labels/gotos */
  luaK_ret(fs, 0, 0);  /* final return */""",
        "lparser.c close_func leaveblock",
    )
    patch_once(
        src / "lparser.c",
        """Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff, const char *name) {
  struct LexState lexstate;
  struct FuncState funcstate;
  lexstate.buff = buff;
  luaX_setinput(L, &lexstate, z, luaS_new(L, name));
  open_func(&lexstate, &funcstate);""",
        """Proto *luaY_parser (lua_State *L, ZIO *z, Mbuffer *buff,
                    Dyndata *dyd, const char *name) {
  struct LexState lexstate;
  struct FuncState funcstate;
  BlockCnt bl;
  lexstate.buff = buff;
  lexstate.dyd = dyd;
  dyd->gt.n = dyd->label.n = 0;
  luaX_setinput(L, &lexstate, z, luaS_new(L, name));
  open_func(&lexstate, &funcstate, &bl);""",
        "lparser.c luaY_parser",
    )
    patch_once(
        src / "lparser.c",
        """static void body (LexState *ls, expdesc *e, int needself, int line) {
  /* body ->  `(' parlist `)' chunk END */
  FuncState new_fs;
  open_func(ls, &new_fs);""",
        """static void body (LexState *ls, expdesc *e, int needself, int line) {
  /* body ->  `(' parlist `)' chunk END */
  FuncState new_fs;
  BlockCnt bl;
  open_func(ls, &new_fs, &bl);""",
        "lparser.c body root block",
    )
    patch_once(
        src / "lparser.c",
        """static int statement (LexState *ls) {
  int line = ls->linenumber;  /* may be needed for error messages */
  switch (ls->t.token) {""",
        """static void checkrepeated (FuncState *fs, Labellist *ll, TString *label) {
  int i;
  for (i = fs->bl->firstlabel; i < ll->n; i++) {
    if (label == ll->arr[i].name) {
      const char *msg = luaO_pushfstring(fs->ls->L,
        "label " LUA_QS " already defined on line %d",
        getstr(label), ll->arr[i].line);
      semerror(fs->ls, msg);
    }
  }
}


static void gotostat (LexState *ls, int pc) {
  int line = ls->linenumber;
  TString *label = str_checkname(ls);
  int g = newlabelentry(ls, &ls->dyd->gt, label, line, pc);
  findlabel(ls, g);  /* close it if label already defined */
}


static void labelstat (LexState *ls, TString *label, int line);

static void skipnoopstat (LexState *ls) {
  while (ls->t.token == ';' || ls->t.token == TK_DBCOLON) {
    if (ls->t.token == ';')
      luaX_next(ls);
    else {
      int lline = ls->linenumber;
      luaX_next(ls);  /* skip '::' */
      labelstat(ls, str_checkname(ls), lline);
    }
  }
}


static void labelstat (LexState *ls, TString *label, int line) {
  /* label -> '::' NAME '::' */
  FuncState *fs = ls->fs;
  Labellist *ll = &ls->dyd->label;
  int l;
  checkrepeated(fs, ll, label);  /* check for repeated labels */
  checknext(ls, TK_DBCOLON);  /* skip double colon */
  /* create new entry for this label */
  l = newlabelentry(ls, ll, label, line, luaK_getlabel(fs));
  skipnoopstat(ls);  /* skip other no-op statements */
  if (ls->t.token != TK_UNTIL && block_follow(ls->t.token)) {  /* label is last no-op statement in the block? */
    /* assume that locals are already out of scope (excluding repeat..until, where cond reads locals) */
    ll->arr[l].nactvar = fs->bl->nactvar;
  }
  findgotos(ls, &ll->arr[l]);
}


static int statement (LexState *ls) {
  int line = ls->linenumber;  /* may be needed for error messages */
  switch (ls->t.token) {
    case ';': {  /* stat -> ';' (empty statement) */
      luaX_next(ls);
      return 0;
    }
    case TK_GOTO: {  /* stat -> 'goto' NAME */
      luaX_next(ls);  /* skip 'goto' */
      gotostat(ls, luaK_jump(ls->fs));
      return 0;
    }
    case TK_DBCOLON: {  /* stat -> '::' NAME '::' */
      luaX_next(ls);  /* skip '::' */
      labelstat(ls, str_checkname(ls), line);
      return 0;
    }""",
        "lparser.c statement goto/label cases",
    )

    # 5g. ldo.c: Dyndata cleanup + transparent LuaJIT bytecode (\x1bLJ\x01 / \x1bLJ\x02) loader
    patch_once(
        src / "ldo.c",
        """#include <setjmp.h>
#include <stdlib.h>
#include <string.h>""",
        """#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#ifdef LOVE_RETROM_LJD2
extern int retrom_decompile_luajit_bytecode(
    const unsigned char *data, size_t size, const char *chunkname,
    char **out_buf, size_t *out_len, char *err_buf, size_t err_cap);
#endif""",
        "ldo.c ljd2 extern",
    )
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
  char *rawbuf;  /* optional buffered binary chunk */
  char *decompiled;  /* optional decompiled LuaJIT source */
};

#ifdef LOVE_RETROM_LJD2
struct RetromMemReader {
  const char *data;
  size_t size;
};

static const char *retrom_mem_reader (lua_State *L, void *ud, size_t *sz) {
  struct RetromMemReader *mr = (struct RetromMemReader *)ud;
  (void)L;
  if (mr->size == 0) return NULL;
  *sz = mr->size;
  mr->size = 0;
  return mr->data;
}
#endif

static void f_parser (lua_State *L, void *ud) {
  int i;
  Proto *tf;
  Closure *cl;
  struct SParser *p = cast(struct SParser *, ud);
  int c = luaZ_lookahead(p->z);
  luaC_checkGC(L);
#ifdef LOVE_RETROM_LJD2
  if (c == LUA_SIGNATURE[0]) {
    size_t cap = 4096;
    size_t len = 0;
    char *raw = (char *)malloc(cap);
    ZIO memz;
    struct RetromMemReader mr;
    if (!raw) luaD_throw(L, LUA_ERRMEM);
    p->rawbuf = raw;
    for (;;) {
      if (p->z->n > 0) {
        size_t avail = p->z->n;
        if (len + avail > cap) {
          while (len + avail > cap) cap *= 2;
          raw = (char *)realloc(p->rawbuf, cap);
          if (!raw) luaD_throw(L, LUA_ERRMEM);
          p->rawbuf = raw;
        }
        memcpy(p->rawbuf + len, p->z->p, avail);
        len += avail;
        p->z->p += avail;
        p->z->n = 0;
      }
      {
        int ch = luaZ_fill(p->z);
        if (ch == EOZ) break;
        if (len + 1 > cap) {
          cap *= 2;
          raw = (char *)realloc(p->rawbuf, cap);
          if (!raw) luaD_throw(L, LUA_ERRMEM);
          p->rawbuf = raw;
        }
        p->rawbuf[len++] = (char)ch;
      }
    }
    if (len >= 4 &&
        (unsigned char)p->rawbuf[0] == 0x1b &&
        p->rawbuf[1] == 'L' &&
        p->rawbuf[2] == 'J' &&
        (p->rawbuf[3] == 1 || p->rawbuf[3] == 2)) {
      char errbuf[256];
      size_t declen = 0;
      errbuf[0] = '\\0';
      if (retrom_decompile_luajit_bytecode(
            (const unsigned char *)p->rawbuf, len, p->name,
            &p->decompiled, &declen, errbuf, sizeof(errbuf)) != 0) {
        luaO_pushfstring(L, "%s",
                         errbuf[0] ? errbuf : "failed to decompile LuaJIT bytecode");
        luaD_throw(L, LUA_ERRSYNTAX);
      }
      mr.data = p->decompiled;
      mr.size = declen;
      luaZ_init(L, &memz, retrom_mem_reader, &mr);
      tf = luaY_parser(L, &memz, &p->buff, &p->dyd, p->name);
    } else {
      mr.data = p->rawbuf;
      mr.size = len;
      luaZ_init(L, &memz, retrom_mem_reader, &mr);
      tf = luaU_undump(L, &memz, &p->buff, p->name);
    }
  } else {
    tf = luaY_parser(L, p->z, &p->buff, &p->dyd, p->name);
  }
#else
  if (c == LUA_SIGNATURE[0])
    tf = luaU_undump(L, p->z, &p->buff, p->name);
  else
    tf = luaY_parser(L, p->z, &p->buff, &p->dyd, p->name);
#endif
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
  p.rawbuf = NULL;
  p.decompiled = NULL;
  p.dyd.gt.arr = NULL; p.dyd.gt.n = 0; p.dyd.gt.size = 0;
  p.dyd.label.arr = NULL; p.dyd.label.n = 0; p.dyd.label.size = 0;
  luaZ_initbuffer(L, &p.buff);
  status = luaD_pcall(L, f_parser, &p, savestack(L, L->top), L->errfunc);
  luaZ_freebuffer(L, &p.buff);
  luaM_freearray(L, p.dyd.gt.arr, p.dyd.gt.size, Labeldesc);
  luaM_freearray(L, p.dyd.label.arr, p.dyd.label.size, Labeldesc);
  if (p.decompiled) free(p.decompiled);
  if (p.rawbuf) free(p.rawbuf);
  return status;
}""",
        "ldo.c f_parser and luaD_protectedparser",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
