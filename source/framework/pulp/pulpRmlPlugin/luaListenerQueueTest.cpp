// The Lua skin-variable listeners post their callbacks to an owned MainThreadQueue: a callback still
// queued when the listeners are destroyed never runs (it used to run against whatever the Lua state
// and its registry held by then). Control: with the listeners alive, the same change runs the
// callback once, so a zero count below is the drop, not a queue that never runs.

#include "juceRmlPlugin/rmlLuaSkinVariables.h"

#include "jucePluginLib/skinVariables.h"

#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlInterfaces.h"

#include "RmlUi/Lua/IncludeLua.h"

#include <CoreFoundation/CoreFoundation.h>

#include <cstdio>
#include <memory>
#include <vector>
#include <string>

namespace
{
	int g_failures = 0;

	// the listeners take the document lock (RmlInterfaces::ScopedAccess) around a callback; no resources are needed
	class NoResources final : public juceRmlUi::DataProvider
	{
	public:
		const char* getResourceByFilename(const std::string&, uint32_t& _dataSize) override { _dataSize = 0; return nullptr; }
		std::vector<std::string> getAllFilenames() override { return {}; }
	};

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if (!_ok)
			++g_failures;
	}

	void spin(const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while (CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
	}

	lua_Integer count(lua_State* _L)
	{
		lua_getglobal(_L, "count");
		const auto c = lua_tointeger(_L, -1);
		lua_pop(_L, 1);
		return c;
	}

	int newCallbackRef(lua_State* _L)
	{
		lua_getglobal(_L, "cb");
		return luaL_ref(_L, LUA_REGISTRYINDEX);
	}
}

int main()
{
	lua_State* L = luaL_newstate();
	luaL_openlibs(L);
	if (luaL_dostring(L, "count = 0; function cb(value, scope) count = count + 1 end") != LUA_OK)
	{
		std::printf("FAIL lua setup\n");
		return 1;
	}

	using Scope = pluginLib::SkinVariables::Scope;
	pluginLib::SkinVariables vars;
	NoResources resources;
	juceRmlUi::RmlInterfaces interfaces(resources);

	// control: alive listeners run the callback once
	{
		auto listeners = std::make_unique<rmlPlugin::LuaSkinVariableListeners>(L, vars, interfaces);
		listeners->add("x", false, Scope::Instance, newCallbackRef(L));
		vars.set("x", int64_t(1), Scope::Instance);
		check(count(L) == 0, "control: the callback waits for the message thread");
		spin(0.3);
		check(count(L) == 1, "control: with the listeners alive it runs once");
	}

	// subject: destroyed before the message thread gets to it
	{
		auto listeners = std::make_unique<rmlPlugin::LuaSkinVariableListeners>(L, vars, interfaces);
		listeners->add("x", false, Scope::Instance, newCallbackRef(L));
		vars.set("x", int64_t(2), Scope::Instance);
		listeners.reset();
		spin(0.3);
		check(count(L) == 1, "a callback queued when the listeners are destroyed never runs");
	}

	lua_close(L);
	std::printf("%s (%d failures)\n", g_failures ? "FAIL" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
