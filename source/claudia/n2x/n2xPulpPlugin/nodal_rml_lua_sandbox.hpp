#pragma once

#include <RmlUi/Lua/IncludeLua.h>

#include "nodal_rml_lua_budget.hpp"
#include "nodal_rml_lua_coroutines.hpp"

namespace pulp_importer_native_nodal {

// Lua disables count hooks while running __gc metamethods. A skin-authored
// finalizer therefore cannot be bounded by the host's execution policy.
// Reject registration explicitly; ordinary metatables and coroutine __close
// remain supported. Native RmlUi userdata finalizers are not changed.
inline int nodal_safe_setmetatable(lua_State *state) {
  if (lua_istable(state, 2)) {
    lua_pushliteral(state, "__gc");
    lua_rawget(state, 2);
    const bool finalizer = !lua_isnil(state, -1);
    lua_pop(state, 1);
    if (finalizer)
      return luaL_error(state, "skin __gc finalizers are unsupported");
  }
  lua_pushvalue(state, lua_upvalueindex(1));
  lua_insert(state, 1);
  lua_call(state, lua_gettop(state) - 1, 1);
  return 1;
}

// The RmlUi skin contract only depends on these source-compatible libraries.
// In particular, do not call luaL_openlibs here: it also installs io, os,
// package, and debug, which would let an authored skin reach the host process.
inline void open_nodal_safe_libraries(lua_State *state) {
  if (state == nullptr)
    return;

  luaL_requiref(state, LUA_GNAME, luaopen_base, 1);
  lua_pop(state, 1);
  luaL_requiref(state, LUA_COLIBNAME, luaopen_coroutine, 1);
  lua_pop(state, 1);
  luaL_requiref(state, LUA_TABLIBNAME, luaopen_table, 1);
  lua_pop(state, 1);
  luaL_requiref(state, LUA_STRLIBNAME, luaopen_string, 1);
  lua_pop(state, 1);
  luaL_requiref(state, LUA_MATHLIBNAME, luaopen_math, 1);
  lua_pop(state, 1);
  luaL_requiref(state, LUA_UTF8LIBNAME, luaopen_utf8, 1);
  lua_pop(state, 1);

  // The base library includes these file-loading entry points. They are not
  // part of the RmlUi compatibility contract and would bypass the asset
  // provider's declared content closure.
  lua_pushnil(state);
  lua_setglobal(state, "dofile");
  lua_pushnil(state);
  lua_setglobal(state, "loadfile");
  install_nodal_coroutine_guards(state);
  lua_getglobal(state, "setmetatable");
  lua_pushcclosure(state, &nodal_safe_setmetatable, 1);
  lua_setglobal(state, "setmetatable");
}

} // namespace pulp_importer_native_nodal
