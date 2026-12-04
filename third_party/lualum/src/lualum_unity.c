/*
** LuaLum Single-TU Amalgamation (Lua 5.4.8 fork for Lumora Engine)
** Compiles the entire LuaLum VM + compiler + sandboxed stdlib in a single translation unit
** (~0.3s build time) and enables cross-file inlining across lvm/lapi/ltable/lgc.
** Excludes unused io/package/debug libraries (liolib.c, loadlib.c, ldblib.c, linit.c).
*/
#define LUA_CORE
#define LUA_LIB
#define ltable_c
#define lvm_c

#include "lprefix.h"
#include "luaconf.h"

/* Core VM & compiler */
#include "lzio.c"
#include "lctype.c"
#include "lopcodes.c"
#include "lmem.c"
#include "lundump.c"
#include "ldump.c"
#include "lstate.c"
#include "lgc.c"
#include "llex.c"
#include "lcode.c"
#include "lparser.c"
#include "ldebug.c"
#include "lfunc.c"
#include "lobject.c"
#include "ltm.c"
#include "lstring.c"
#include "ltable.c"
#include "ldo.c"
#include "lvm.c"
#include "lapi.c"

/* Auxiliary & sandboxed standard libraries only */
#include "lauxlib.c"
#include "lbaselib.c"
#include "lcorolib.c"
#include "lmathlib.c"
#include "loslib.c"
#include "lstrlib.c"
#include "ltablib.c"
#include "lutf8lib.c"
