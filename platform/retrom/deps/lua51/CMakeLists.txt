cmake_minimum_required(VERSION 3.16)
project(lua51 C)

if(NOT LUA_SRC_DIR)
  message(FATAL_ERROR "LUA_SRC_DIR is required")
endif()

set(LUA_CORE_SOURCES
  "${LUA_SRC_DIR}/src/lapi.c"
  "${LUA_SRC_DIR}/src/lauxlib.c"
  "${LUA_SRC_DIR}/src/lbaselib.c"
  "${LUA_SRC_DIR}/src/lcode.c"
  "${LUA_SRC_DIR}/src/ldblib.c"
  "${LUA_SRC_DIR}/src/ldebug.c"
  "${LUA_SRC_DIR}/src/ldo.c"
  "${LUA_SRC_DIR}/src/ldump.c"
  "${LUA_SRC_DIR}/src/lfunc.c"
  "${LUA_SRC_DIR}/src/lgc.c"
  "${LUA_SRC_DIR}/src/linit.c"
  "${LUA_SRC_DIR}/src/liolib.c"
  "${LUA_SRC_DIR}/src/llex.c"
  "${LUA_SRC_DIR}/src/lmathlib.c"
  "${LUA_SRC_DIR}/src/lmem.c"
  "${LUA_SRC_DIR}/src/loadlib.c"
  "${LUA_SRC_DIR}/src/lobject.c"
  "${LUA_SRC_DIR}/src/lopcodes.c"
  "${LUA_SRC_DIR}/src/loslib.c"
  "${LUA_SRC_DIR}/src/lparser.c"
  "${LUA_SRC_DIR}/src/lstate.c"
  "${LUA_SRC_DIR}/src/lstring.c"
  "${LUA_SRC_DIR}/src/lstrlib.c"
  "${LUA_SRC_DIR}/src/ltable.c"
  "${LUA_SRC_DIR}/src/ltablib.c"
  "${LUA_SRC_DIR}/src/ltm.c"
  "${LUA_SRC_DIR}/src/lundump.c"
  "${LUA_SRC_DIR}/src/lvm.c"
  "${LUA_SRC_DIR}/src/lzio.c"
)

add_library(lua STATIC ${LUA_CORE_SOURCES})
target_include_directories(lua PUBLIC "${LUA_SRC_DIR}/src")
target_compile_definitions(lua PRIVATE LOVE_RETROM_LJD2=1)
target_compile_options(lua PRIVATE -w)

install(TARGETS lua ARCHIVE DESTINATION lib)
install(FILES
  "${LUA_SRC_DIR}/src/lua.h"
  "${LUA_SRC_DIR}/src/luaconf.h"
  "${LUA_SRC_DIR}/src/lualib.h"
  "${LUA_SRC_DIR}/src/lauxlib.h"
  "${LUA_SRC_DIR}/etc/lua.hpp"
  DESTINATION include
)
