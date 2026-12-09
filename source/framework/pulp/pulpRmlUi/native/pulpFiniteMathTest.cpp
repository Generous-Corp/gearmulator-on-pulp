// The Pulp lane builds with -Ofast, whose finite-math assumption turns std::isnan, std::isinf and std::isfinite into
// constants and folds an infinity used as a starting value. Code that tests for them is built with
// -fno-finite-math-only. This runs each such code path with a NaN or an infinity and checks the answer is the
// one the code means: a path built without the flag fails here, not in a host.

#include "baseLib/json.h"
#include "baseLib/propertyMap.h"

// the bundled Lua is built as C++, as RmlUi's Lua bindings include it
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include <cstdio>
#include <string>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::string lua(const char* _code)
	{
		lua_State* L = luaL_newstate();
		luaL_openlibs(L);
		std::string out;
		if (luaL_dostring(L, _code) == 0)
			out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
		else
			out = std::string("error: ") + lua_tostring(L, -1);
		lua_close(L);
		return out;
	}
}

int main()
{
	// baseLib: a property that parses to NaN or infinity reads as the default, and JSON writes them as null
	baseLib::PropertyMap p;
	p.add("a", "nan");
	p.add("b", "inf");
	p.add("c", "-inf");
	p.add("d", "2.5");
	check(p.getFloat("a", 7.0f) == 7.0f, "PropertyMap: a NaN property reads as the default");
	check(p.getFloat("b", 7.0f) == 7.0f && p.getFloat("c", 7.0f) == 7.0f, "PropertyMap: an infinite property reads as the default");
	check(p.getFloat("d", 7.0f) == 2.5f, "PropertyMap control: a number reads as itself");

	const double nan = std::strtod("nan", nullptr), inf = std::strtod("inf", nullptr);
	baseLib::json::Value arr = baseLib::json::Value::makeArray();
	arr.add(baseLib::json::Value(nan));
	arr.add(baseLib::json::Value(inf));
	arr.add(baseLib::json::Value(1.5));
	const auto text = baseLib::json::toString(arr, true);
	check(text.find("null") != std::string::npos && text.find("nan") == std::string::npos && text.find("inf") == std::string::npos,
	      "json: NaN and infinity are written as null (" + text + ")");
	check(text.find("1.5") != std::string::npos, "json control: a finite double is written as itself");

	// Lua, as the skins' scripts run it
	check(lua("local ok = pcall(function() local t = {} t[0/0] = 1 end) return tostring(ok)") == "false", "Lua: a NaN table key is an error");
	check(lua("local t = {} t[1] = 1 return tostring(pcall(function() t[1] = 2 end))") == "true", "Lua control: an ordinary key is accepted");
	check(lua("return tostring(math.huge)") == "inf" && lua("return tostring(-math.huge)") == "-inf", "Lua: math.huge prints as inf");
	check(lua("return tostring(0/0 ~= 0/0)") == "true", "Lua: NaN is not equal to itself");
	check(lua("return string.format('%.1f', 1/0)") == "inf", "Lua: string.format of an infinity");

	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
