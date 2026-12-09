#pragma once
#include <RmlUi/Lua/IncludeLua.h>
#include <chrono>
#include <cstdint>
namespace pulp_importer_native_nodal {
// Protect every production script entry point, including a script's initial
// chunk and named callback dispatch. The instruction limit handles tight
// loops deterministically; the monotonic deadline also bounds a single hook
// interval on a heavily loaded UI thread. Lua is only entered from the UI
// thread, never from the audio callback.
class NodalLuaProtectedCall final {
public:
  static constexpr int kHookInterval = 1000;
  static constexpr std::uint64_t kInstructionBudget = 1000000;
  static constexpr std::chrono::seconds kWallClockBudget{3};

  static int run(lua_State *state, int nargs, int nresults) noexcept {
    if (state == nullptr)
      return LUA_ERRRUN;
    NodalLuaProtectedCall guard(state);
    if (!guard.charge_parents()) {
      lua_pop(state, nargs + 1);
      lua_pushliteral(state, "lua execution nested budget exceeded");
      return LUA_ERRRUN;
    }
    return lua_pcall(state, nargs, nresults, 0);
  }

  static int resume(lua_State *thread, lua_State *from, int nargs,
                    int *results) noexcept {
    // Coroutine creation copies the parent's hook and extraspace. Never keep
    // a pointer to that stack guard across yield/resume boundaries.
    lua_sethook(thread, nullptr, 0, 0);
    *static_cast<void **>(lua_getextraspace(thread)) = nullptr;
    NodalLuaProtectedCall guard(thread);
    if (!guard.charge_parents()) {
      lua_pushliteral(thread, "lua execution nested budget exceeded");
      *results = 1;
      return LUA_ERRRUN;
    }
    return lua_resume(thread, from, nargs, results);
  }
  static int close_thread(lua_State *thread, lua_State *from) noexcept {
    lua_sethook(thread, nullptr, 0, 0);
    *static_cast<void **>(lua_getextraspace(thread)) = nullptr;
    NodalLuaProtectedCall guard(thread);
    if (!guard.charge_parents()) {
      lua_pushliteral(thread, "lua execution nested budget exceeded");
      return LUA_ERRRUN;
    }
    return lua_closethread(thread, from);
  }

  static void destroy(lua_State *state) noexcept {
    if (!state)
      return;
    NodalLuaProtectedCall guard(state);
    lua_close(state);
    // lua_close runs finalizers before freeing the state. The guard must not
    // restore a hook or extraspace into that freed allocation.
    guard.state_ = nullptr;
  }

  // Can also surround native RmlUi operations whose Lua calls are internal.
  explicit NodalLuaProtectedCall(lua_State *state) : state_(state) {
    auto *slot = static_cast<void **>(lua_getextraspace(state_));
    previous_ = *slot;
    previous_hook_ = lua_gethook(state_);
    previous_mask_ = lua_gethookmask(state_);
    previous_count_ = lua_gethookcount(state_);
    parent_ = active_;
    active_ = this;
    *slot = this;
    lua_sethook(state_, &hook, LUA_MASKCOUNT, kHookInterval);
    deadline_ = std::chrono::steady_clock::now() + kWallClockBudget;
  }

  ~NodalLuaProtectedCall() {
    active_ = parent_;
    if (!state_)
      return;
    auto *slot = static_cast<void **>(lua_getextraspace(state_));
    *slot = previous_;
    lua_sethook(state_, previous_hook_, previous_mask_, previous_count_);
  }
  NodalLuaProtectedCall(const NodalLuaProtectedCall &) = delete;
  NodalLuaProtectedCall &operator=(const NodalLuaProtectedCall &) = delete;

private:
  bool charge_parents() noexcept {
    // Reinstalling a Lua count hook resets its partial instruction counter.
    // Charge that unobserved interval on nested entry so tiny repeated calls
    // cannot indefinitely postpone the enclosing hook.
    for (auto *parent = parent_; parent; parent = parent->parent_) {
      parent->instructions_ += kHookInterval;
      if (parent->instructions_ > kInstructionBudget ||
          std::chrono::steady_clock::now() >= parent->deadline_) {
        return false;
      }
    }
    return true;
  }
  static void hook(lua_State *state, lua_Debug *) {
    auto *guard = static_cast<NodalLuaProtectedCall *>(
        *static_cast<void **>(lua_getextraspace(state)));
    if (guard == nullptr) {
      luaL_error(state, "lua execution guard unavailable");
      return;
    }
    // Nested protected entry points consume the enclosing operation's budget
    // too, rather than obtaining an unlimited series of fresh budgets.
    for (auto *active = guard; active; active = active->parent_) {
      active->instructions_ += kHookInterval;
      if (active->instructions_ > kInstructionBudget)
        luaL_error(state, "lua execution instruction budget exceeded");
      if (std::chrono::steady_clock::now() >= active->deadline_)
        luaL_error(state, "lua execution time budget exceeded");
    }
  }

  static inline thread_local NodalLuaProtectedCall *active_ = nullptr;
  lua_State *state_ = nullptr;
  void *previous_ = nullptr;
  lua_Hook previous_hook_ = nullptr;
  int previous_mask_ = 0, previous_count_ = 0;
  NodalLuaProtectedCall *parent_ = nullptr;
  std::uint64_t instructions_ = 0;
  std::chrono::steady_clock::time_point deadline_{};
};

} // namespace pulp_importer_native_nodal
