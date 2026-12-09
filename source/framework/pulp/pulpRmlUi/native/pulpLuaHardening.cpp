#include "pulpLuaHardening.h"

#include "RmlUi/Core/Log.h"
#include "RmlUi/Lua/IncludeLua.h"

#include <chrono>
#include <cstring>
#include <new>

namespace pulpRmlUi
{
	namespace
	{
		constexpr const char* kStateKey = "pulp.luaHardening";
		constexpr int kHookInstructions = 1000;

		struct HardeningState
		{
			LuaHardeningLimits limits;
			double shutdownStart = -1.0;
		};

		double now()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		HardeningState* hardeningState(lua_State* _L)
		{
			lua_getfield(_L, LUA_REGISTRYINDEX, kStateKey);
			auto* s = static_cast<HardeningState*>(lua_touserdata(_L, -1));
			lua_pop(_L, 1);
			return s;
		}

		// A finalizer's coroutine keeps its deadline in the thread's extra space, which is
		// per thread and otherwise unused.
		void setDeadline(lua_State* _co, const double _deadline)
		{
			static_assert(LUA_EXTRASPACE >= sizeof(double), "the deadline needs the thread's extra space");
			std::memcpy(lua_getextraspace(_co), &_deadline, sizeof(double));
		}

		double deadline(lua_State* _co)
		{
			double d;
			std::memcpy(&d, lua_getextraspace(_co), sizeof(double));
			return d;
		}

		void deadlineHook(lua_State* _co, lua_Debug*)
		{
			if (now() > deadline(_co))
				luaL_error(_co, "finalizer exceeded its time limit");
		}

		// The __gc that runs in place of a script's own: the original, in a fresh coroutine
		// whose hook enforces the deadline (finalizers run with hooks off on their own thread).
		int boundedFinalizer(lua_State* _L)
		{
			auto* s = hardeningState(_L);
			if (!s)
				return 0;
			const double t = now();
			double end = t + s->limits.finalizerSeconds;
			if (s->shutdownStart >= 0.0)
			{
				const double shutdownEnd = s->shutdownStart + s->limits.shutdownSeconds;
				if (t >= shutdownEnd)
					return 0;	// the shutdown budget is spent: skip it
				if (shutdownEnd < end)
					end = shutdownEnd;
			}

			lua_State* co = lua_newthread(_L);
			lua_pushvalue(_L, lua_upvalueindex(1));
			lua_pushvalue(_L, 1);
			lua_xmove(_L, co, 2);
			setDeadline(co, end);
			lua_sethook(co, deadlineHook, LUA_MASKCOUNT, kHookInstructions);

			int results = 0;
			const int status = lua_resume(co, _L, 1, &results);
			// logged like any other script error, except at shutdown, when RmlUi is
			// being torn down around lua_close
			if (status != LUA_OK && status != LUA_YIELD && s->shutdownStart < 0.0)
			{
				const char* msg = lua_tostring(co, -1);
				Rml::Log::Message(Rml::Log::LT_WARNING, "error in __gc: %s", msg ? msg : "(no message)");
			}
			lua_pop(_L, 1);	// the coroutine
			return 0;
		}

		// setmetatable that bounds a finalizer: a metatable with a raw __gc gets the wrapper
		// in that field before the real setmetatable marks the object for finalization.
		int boundedSetmetatable(lua_State* _L)
		{
			if (lua_istable(_L, 2))
			{
				lua_pushliteral(_L, "__gc");
				lua_rawget(_L, 2);
				const bool wrap = !lua_isnil(_L, -1) && lua_tocfunction(_L, -1) != boundedFinalizer;
				if (wrap)
				{
					lua_pushcclosure(_L, boundedFinalizer, 1);	// the original is its upvalue
					lua_pushliteral(_L, "__gc");
					lua_insert(_L, -2);
					lua_rawset(_L, 2);
				}
				else
				{
					lua_pop(_L, 1);
				}
			}
			const int args = lua_gettop(_L);
			lua_pushvalue(_L, lua_upvalueindex(1));
			lua_insert(_L, 1);
			lua_call(_L, args, LUA_MULTRET);
			return lua_gettop(_L);
		}
	}

	void hardenLuaState(lua_State* _L, const LuaHardeningLimits& _limits)
	{
		if (!_L || hardeningState(_L))
			return;

		for (const char* name : {"dofile", "loadfile", "require", "package", "io", "os"})
		{
			lua_pushnil(_L);
			lua_setglobal(_L, name);
		}

		auto* s = static_cast<HardeningState*>(lua_newuserdatauv(_L, sizeof(HardeningState), 0));
		new (s) HardeningState{_limits, -1.0};
		lua_setfield(_L, LUA_REGISTRYINDEX, kStateKey);

		lua_getglobal(_L, "setmetatable");
		lua_pushcclosure(_L, boundedSetmetatable, 1);
		lua_setglobal(_L, "setmetatable");
	}

	void beginLuaShutdown(lua_State* _L)
	{
		if (auto* s = _L ? hardeningState(_L) : nullptr)
			s->shutdownStart = now();
	}
}
