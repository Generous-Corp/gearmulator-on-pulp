#include "nodal_rml_lua_sandbox.hpp"

#include "nodal_test_require.hpp"
#include <cstring>

namespace {
void prior_hook(lua_State *, lua_Debug *) {}
int nested_call(lua_State *state) {
  if (luaL_loadstring(state, "return 42") != LUA_OK)
    return lua_error(state);
  if (pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 1) !=
      LUA_OK)
    return lua_error(state);
  return 1;
}
const char *top_error(lua_State *state) {
  return lua_gettop(state) == 0 ? "" : lua_tostring(state, -1);
}
} // namespace

int main() {
  lua_State *state = luaL_newstate();
  NODAL_REQUIRE(state != nullptr);
  pulp_importer_native_nodal::open_nodal_safe_libraries(state);

  // The documented source-compatible libraries remain available.
  NODAL_REQUIRE(luaL_dostring(state, "assert(type(coroutine.create) == 'function'); "
                              "assert(table.concat({ 'a', 'b' }) == 'ab'); "
                              "assert(string.upper('nodal') == 'NODAL'); "
                              "assert(math.floor(2.9) == 2); "
                              "assert(utf8.len('Nodal') == 5); "
                              "assert(type(params) == 'nil')") == LUA_OK);

  // Host file/process/debug loaders are absent even though base is present.
  NODAL_REQUIRE(luaL_dostring(state,
                       "assert(io == nil and os == nil and package == nil and "
                       "debug == nil); "
                       "assert(dofile == nil and loadfile == nil)") == LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(state, "return 42") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 1) ==
         LUA_OK);
  NODAL_REQUIRE(lua_tointeger(state, -1) == 42);
  lua_pop(state, 1);

  // An unbounded callback must return a Lua error and leave the state usable.
  NODAL_REQUIRE(luaL_loadstring(state, "while true do end") == LUA_OK);
  const int result =
      pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0);
  NODAL_REQUIRE(result != LUA_OK);
  const char *error = top_error(state);
  NODAL_REQUIRE(error != nullptr && std::strstr(error, "budget") != nullptr);
  lua_pop(state, 1);
  NODAL_REQUIRE(luaL_dostring(state, "assert(6 * 7 == 42)") == LUA_OK);

  // A nested call must restore the outer guard; otherwise the following
  // infinite loop hangs. CTest's timeout is an independent outer safety bound.
  lua_pushcfunction(state, nested_call);
  lua_setglobal(state, "nested_call");
  lua_sethook(state, prior_hook, LUA_MASKCOUNT, 37);
  NODAL_REQUIRE(luaL_loadstring(state,
                         "assert(nested_call() == 42); while true do end") ==
         LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) !=
         LUA_OK);
  NODAL_REQUIRE(lua_gethook(state) == prior_hook);
  NODAL_REQUIRE(lua_gethookmask(state) == LUA_MASKCOUNT &&
         lua_gethookcount(state) == 37);
  lua_pop(state, 1);
  lua_sethook(state, nullptr, 0, 0);
  // Short nested chunks reset Lua's hook counter. They must not be able to
  // evade the enclosing budget by never reaching one full hook interval.
  NODAL_REQUIRE(luaL_loadstring(state, "while true do nested_call() end") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) !=
         LUA_OK);
  NODAL_REQUIRE(std::strstr(top_error(state), "budget") != nullptr);
  lua_pop(state, 1);
  // A coroutine survives the guard that created it, then yields and resumes
  // through separate guarded host calls. Its extraspace must never retain a
  // pointer to the earlier stack guard.
  NODAL_REQUIRE(luaL_loadstring(state,
                         "co=coroutine.create(function(v) "
                         "coroutine.yield(v+1); return 42 end)") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(
             state, "local ok,v=coroutine.resume(co,4);assert(ok and v==5)") ==
         LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(state,
                         "local ok,v=coroutine.resume(co);assert(ok and "
                         "v==42);assert(coroutine.close(co))") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(
             state, "local f=coroutine.wrap(function() coroutine.yield(9); "
                    "return 10 end);assert(f()==9 and f()==10)") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(
             state, "co=coroutine.create(function() while true do end end)") ==
         LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(state, "local ok,e=coroutine.resume(co);assert(not ok "
                                "and string.find(e,'budget'))") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(
             state,
             "local ok,e=pcall(coroutine.wrap(function() while true do "
             "end end));assert(not ok and string.find(e,'budget'))") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(state,
                         "while true do local co=coroutine.create(function() "
                         "return 1 end);coroutine.resume(co) end") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) !=
         LUA_OK);
  lua_pop(state, 1);
  NODAL_REQUIRE(luaL_loadstring(
             state,
             "co=coroutine.create(function() local x <close> = "
             "setmetatable({}, {__close=function() while true do end "
             "end});coroutine.yield() end);assert(coroutine.resume(co))") ==
         LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(state, "local ok,e=coroutine.close(co);assert(not ok "
                                "and string.find(e,'budget'))") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  NODAL_REQUIRE(luaL_loadstring(
             state,
             "local ok,e=pcall(setmetatable,{}, {__gc=function() while true do "
             "end end});assert(not ok and string.find(e,'unsupported'))") ==
         LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  // False is nonnil and would mark a table for later __gc mutation too.
  NODAL_REQUIRE(luaL_loadstring(
             state,
             "assert(not pcall(setmetatable,{}, {__gc=false})); local mt={}; "
             "late=setmetatable({},mt);mt.__gc=function() error('late gc ran') "
             "end; local dynamic=setmetatable({}, {__index=function(_,k) if "
             "k=='__gc' then return function() error('lookup gc ran') end end "
             "end});looked_up=setmetatable({},dynamic)") == LUA_OK);
  NODAL_REQUIRE(pulp_importer_native_nodal::NodalLuaProtectedCall::run(state, 0, 0) ==
         LUA_OK);
  pulp_importer_native_nodal::NodalLuaProtectedCall::destroy(state);
  return 0;
}
