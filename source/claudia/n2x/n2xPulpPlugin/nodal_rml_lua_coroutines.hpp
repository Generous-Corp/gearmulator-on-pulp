#pragma once
#include "nodal_rml_lua_budget.hpp"

namespace pulp_importer_native_nodal {
// Preserve create/resume/yield/wrap/close while rebinding execution budgets on
// every entry. Stock coroutine resume can inherit a dead main-stack hook.
class NodalLuaCoroutines final {
public:
  static void install(lua_State *state) {
    lua_getglobal(state, "coroutine");
    const luaL_Reg replacements[] = {{"create", create},
                                     {"resume", resume},
                                     {"wrap", wrap},
                                     {"close", close},
                                     {nullptr, nullptr}};
    luaL_setfuncs(state, replacements, 0);
    lua_pop(state, 1);
  }

private:
  static lua_State *new_thread(lua_State *state) {
    luaL_checktype(state, 1, LUA_TFUNCTION);
    auto *thread = lua_newthread(state);
    lua_sethook(thread, nullptr, 0, 0);
    *static_cast<void **>(lua_getextraspace(thread)) = nullptr;
    lua_pushvalue(state, 1);
    lua_xmove(state, thread, 1);
    return thread;
  }
  static int create(lua_State *state) {
    new_thread(state);
    return 1;
  }
  static bool running(lua_State *thread) {
    lua_Debug frame;
    return lua_status(thread) == LUA_OK && lua_getstack(thread, 0, &frame);
  }
  static int transfer_resume(lua_State *state, lua_State *thread, int nargs) {
    if (thread == state || running(thread)) {
      lua_pushliteral(state, "cannot resume running coroutine");
      return -1;
    }
    if (!lua_checkstack(thread, nargs)) {
      lua_pushliteral(state, "too many coroutine arguments");
      return -1;
    }
    lua_xmove(state, thread, nargs);
    int results = 0;
    const int status =
        NodalLuaProtectedCall::resume(thread, state, nargs, &results);
    if (status == LUA_OK || status == LUA_YIELD) {
      if (!lua_checkstack(state, results + 1)) {
        lua_pop(thread, results);
        lua_pushliteral(state, "too many coroutine results");
        return -1;
      }
      lua_xmove(thread, state, results);
      return results;
    }
    lua_xmove(thread, state, 1);
    return -1;
  }
  static int resume(lua_State *state) {
    auto *thread = lua_tothread(state, 1);
    luaL_argcheck(state, thread != nullptr, 1, "thread expected");
    const int results = transfer_resume(state, thread, lua_gettop(state) - 1);
    lua_pushboolean(state, results >= 0);
    lua_insert(state, -(results >= 0 ? results : 1) - 1);
    return results >= 0 ? results + 1 : 2;
  }
  static int wrapped_resume(lua_State *state) {
    auto *thread = lua_tothread(state, lua_upvalueindex(1));
    const int results = transfer_resume(state, thread, lua_gettop(state));
    if (results >= 0)
      return results;
    // Close pending to-be-closed locals under the same bounded policy.
    if (!running(thread))
      (void)NodalLuaProtectedCall::close_thread(thread, state);
    return lua_error(state);
  }
  static int wrap(lua_State *state) {
    new_thread(state);
    lua_pushcclosure(state, wrapped_resume, 1);
    return 1;
  }
  static int close(lua_State *state) {
    auto *thread = lua_tothread(state, 1);
    luaL_argcheck(state, thread != nullptr, 1, "thread expected");
    if (thread == state || running(thread))
      return luaL_error(state, "cannot close running coroutine");
    const int status = NodalLuaProtectedCall::close_thread(thread, state);
    lua_pushboolean(state, status == LUA_OK);
    if (status == LUA_OK)
      return 1;
    lua_xmove(thread, state, 1);
    return 2;
  }
};
inline void install_nodal_coroutine_guards(lua_State *state) {
  NodalLuaCoroutines::install(state);
}
} // namespace pulp_importer_native_nodal
