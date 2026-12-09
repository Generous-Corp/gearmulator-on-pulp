#pragma once

// Hardening of the skin Lua state on the Pulp lane. Both are documented divergences from
// the original, which keeps stock Lua behaviour here:
//
// - No filesystem access: dofile, loadfile, require, package, io and os are removed. The
//   original's sandbox keeps dofile and loadfile, which read any file the host can read.
//   No shipped skin uses any of them.
// - Bounded finalizers: a table's __gc runs in its own coroutine under a deadline, because
//   Lua runs finalizers with debug hooks off, so the script timeout never reaches one. A
//   finalizer that overruns is stopped with an error (logged as a Lua warning); one that
//   returns runs as before. After beginLuaShutdown(), all finalizers share one budget and
//   the ones left when it is spent are skipped, so lua_close cannot hang the editor.
//
// Only finalizers set through setmetatable() from scripts are bounded; Lua marks an object
// for finalization when its metatable has __gc at that call, and the wrapper replaces that
// field there. A script reading getmetatable(x).__gc back sees the wrapper.

struct lua_State;

namespace pulpRmlUi
{
	struct LuaHardeningLimits
	{
		double finalizerSeconds = 0.5;	// each finalizer call
		double shutdownSeconds = 2.0;	// all finalizers after beginLuaShutdown()
	};

	// Call once on a fresh state, after the libraries are open and before any script runs.
	void hardenLuaState(lua_State* _L, const LuaHardeningLimits& _limits = {});

	// Call before lua_close (Rml::Shutdown). Starts the shared finalizer budget.
	void beginLuaShutdown(lua_State* _L);
}
