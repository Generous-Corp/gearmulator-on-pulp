#pragma once
#include "nodal_rml_lua_skinvars.hpp"
#include "nodal_test_require.hpp"
#include <cstdio>

inline void test_nodal_skinvars() {
  using namespace pulp_importer_native_nodal;
  auto values = std::make_shared<NodalSkinVariables>();
  auto run = [](lua_State *state, const char *code) {
    const int result = luaL_dostring(state, code);
    if (result != LUA_OK)
      std::fprintf(stderr, "skinvars: %s\n", lua_tostring(state, -1));
    NODAL_REQUIRE(result == LUA_OK);
  };
  lua_State *state = luaL_newstate();
  luaL_openlibs(state);
  bool failed = false;
  NodalLuaSkinVariables binding(values);
  binding.install(state, &failed);
  run(state, R"(
    assert(select('#',skinvars.set('x',1.5))==0)
    assert(skinvars.get('x')==2 and math.type(skinvars.get('x'))=='integer')
    skinvars.set('x',-1.5);assert(skinvars.get('x')==-2)
    skinvars.set('x',true);assert(skinvars.get('x')==1)
    skinvars.set('x',false);assert(skinvars.get('x')==0)
    skinvars.set('x','001');assert(skinvars.get('x')=='001')
    assert(not pcall(skinvars.set,'x',0/0))
    assert(not pcall(skinvars.set,'x',math.huge))
    assert(not pcall(skinvars.set,'x',9223372036854775808.0))
    skinvars.set('x',math.maxinteger);assert(skinvars.get('x')==math.maxinteger)
    skinvars.set('x',math.mininteger);assert(skinvars.get('x')==math.mininteger)
    assert(skinvars.remove('x') and not skinvars.remove('x'))
    skinvars.set('x',10,'global')
    assert(skinvars.get('x')==10 and skinvars.get('x','instance')==nil)
    skinvars.set('x',20)
    events={};scoped={}
    id=skinvars.onChange('x',function(v,s) table.insert(events,{v,s}) end)
    gid=skinvars.onChange('x',function(v,s) table.insert(scoped,{v,s}) end,'global')
    skinvars.set('x',11,'global');skinvars.set('x',11,'global')
    skinvars.set('x',21);skinvars.remove('x');skinvars.remove('x','global')
    assert(#events==0)
  )");
  binding.dispatch();
  NODAL_REQUIRE(!failed);
  run(state, R"(
    assert(#events==4 and events[1][1]==20 and events[1][2]=='global')
    assert(events[2][1]==21 and events[3][1]==11 and events[4][1]==nil)
    assert(#scoped==2 and scoped[1][1]==11 and scoped[2][1]==nil)
    assert(select('#',skinvars.removeListener(id))==0)
    skinvars.removeListener(gid)
    n=0
    rid=skinvars.onChange('r',function(v)
      n=n+1;skinvars.removeListener(rid)
      skinvars.set('r',v+1)
      skinvars.onChange('r',function() n=n+100 end)
    end)
    skinvars.set('r',1)
  )");
  binding.dispatch();
  binding.dispatch();
  run(state,
      "assert(n==1 and skinvars.get('r')==2);skinvars.set('persistent',42)");
  binding.uninstall();
  lua_close(state);
  state = luaL_newstate();
  luaL_openlibs(state);
  binding.install(state, &failed);
  run(state, "assert(skinvars.get('persistent')==42); for i=1,300 do "
             "skinvars.set('unobserved',i) end");
  binding.dispatch();
  NODAL_REQUIRE(!failed);
  run(state,
      "called=false;local id=skinvars.onChange('removed',function() "
      "called=true end);skinvars.set('removed',1);skinvars.removeListener(id)");
  binding.dispatch();
  run(state, "assert(not called)");
  // Existing products do not live-broadcast global config changes upstream.
  NodalSkinVariables isolated;
  NODAL_REQUIRE(!isolated.get("persistent"));
  auto first = values->subscribe();
  auto second = values->subscribe();
  NODAL_REQUIRE(values->set("global-proof", int64_t{4},
                     NodalSkinVariables::Scope::global));
  NODAL_REQUIRE(values->take(first).events.size() == 1 &&
         values->take(second).events.size() == 1);
  NODAL_REQUIRE(!isolated.get("global-proof"));
  run(state, "skinvars.onChange('bad',function() error('expected') "
             "end);skinvars.set('bad',1)");
  binding.dispatch();
  NODAL_REQUIRE(failed);
  binding.uninstall();
  lua_close(state);
  failed = false;
  state = luaL_newstate();
  luaL_openlibs(state);
  binding.install(state, &failed);
  run(state, "skinvars.onChange('runaway',function() while true do end "
             "end);skinvars.set('runaway',1)");
  binding.dispatch();
  NODAL_REQUIRE(failed);
  binding.uninstall();
  lua_close(state);
  failed = false;
  state = luaL_newstate();
  luaL_openlibs(state);
  binding.install(state, &failed);
  run(state,
      "skinvars.onChange('flood',function() error('must not dispatch "
      "incomplete batch') end);for i=1,257 do skinvars.set('flood',i) end");
  binding.dispatch();
  NODAL_REQUIRE(failed);
  binding.uninstall();
  lua_close(state);
  auto overflow = values->subscribe();
  for (int i = 0; i < 257; ++i)
    NODAL_REQUIRE(values->set("overflow", int64_t{i}));
  auto batch = values->take(overflow);
  NODAL_REQUIRE(batch.events.size() == 256 && batch.overflow);
}
