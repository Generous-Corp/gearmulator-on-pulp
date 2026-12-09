#pragma once
#include "nodal_rml_lua_budget.hpp"
#include "nodal_skin_variables.hpp"
#include <cmath>
#include <limits>

namespace pulp_importer_native_nodal {
class NodalLuaSkinVariables final {
public:
  explicit NodalLuaSkinVariables(std::shared_ptr<NodalSkinVariables> values)
      : values_(std::move(values)) {}
  void set_failure_latch(bool *failed) { failed_ = failed; }
  void install(lua_State *state, bool *failed) {
    uninstall();
    state_ = state;
    failed_ = failed;
    mailbox_ = values_->subscribe(false);
    lua_newtable(state);
    const luaL_Reg functions[] = {{"get", get},
                                  {"set", set},
                                  {"remove", remove},
                                  {"onChange", on_change},
                                  {"removeListener", remove_listener},
                                  {nullptr, nullptr}};
    lua_pushlightuserdata(state, this);
    luaL_setfuncs(state, functions, 1);
    lua_setglobal(state, "skinvars");
  }
  void uninstall() {
    if (state_)
      for (const auto &[id, listener] : listeners_)
        luaL_unref(state_, LUA_REGISTRYINDEX, listener.ref);
    listeners_.clear();
    mailbox_.reset();
    state_ = nullptr;
  }
  void dispatch() {
    if (!state_ || (failed_ && *failed_))
      return;
    auto batch = values_->take(mailbox_);
    if (batch.overflow) {
      if (failed_)
        *failed_ = true;
      return;
    }
    for (const auto &event : batch.events) {
      // Copy identities first; callbacks may remove themselves or register new
      // listeners. New listeners never observe mutations before registration.
      std::vector<uint64_t> ids;
      for (const auto &[id, listener] : listeners_)
        if (listener.name == event.name && listener.after < event.sequence &&
            (listener.scope == Scope::fallback ||
             listener.scope == event.changed))
          ids.push_back(id);
      for (const auto id : ids) {
        if (failed_ && *failed_)
          return;
        const auto found = listeners_.find(id);
        if (found == listeners_.end())
          continue;
        const int ref = found->second.ref;
        const auto &value = found->second.scope == Scope::fallback
                                ? event.effective
                                : event.scoped;
        lua_rawgeti(state_, LUA_REGISTRYINDEX, ref);
        push(state_, value);
        lua_pushstring(state_,
                       event.changed == Scope::global ? "global" : "instance");
        if (NodalLuaProtectedCall::run(state_, 2, 0) != LUA_OK) {
          lua_pop(state_, 1);
          if (failed_)
            *failed_ = true;
          const auto current = listeners_.find(id);
          if (current != listeners_.end() && current->second.ref == ref) {
            values_->unobserve(mailbox_, current->second.name,
                               current->second.scope);
            luaL_unref(state_, LUA_REGISTRYINDEX, ref);
            listeners_.erase(current);
          }
        }
      }
    }
  }

private:
  using Scope = NodalSkinVariables::Scope;
  using Value = NodalSkinVariables::Value;
  struct Listener {
    std::string name;
    Scope scope;
    int ref;
    uint64_t after;
  };
  static NodalLuaSkinVariables &self(lua_State *state) {
    return *static_cast<NodalLuaSkinVariables *>(
        lua_touserdata(state, lua_upvalueindex(1)));
  }
  static Scope scope(lua_State *state, int index, Scope omitted) {
    if (lua_isnoneornil(state, index))
      return omitted;
    const auto *text = luaL_checkstring(state, index);
    if (std::string_view(text) == "instance")
      return Scope::instance;
    if (std::string_view(text) == "global")
      return Scope::global;
    luaL_error(state, "scope must be 'instance' or 'global'");
    return omitted;
  }
  static void push(lua_State *state, const std::optional<Value> &value) {
    if (!value)
      lua_pushnil(state);
    else if (const auto *number = std::get_if<int64_t>(&*value))
      lua_pushinteger(state, *number);
    else {
      const auto &text = std::get<std::string>(*value);
      lua_pushlstring(state, text.data(), text.size());
    }
  }
  static int get(lua_State *state) {
    const char *name = luaL_checkstring(state, 1);
    const auto selected = scope(state, 2, Scope::fallback);
    push(state, self(state).values_->get(name, selected));
    return 1;
  }
  static int set(lua_State *state) {
    const char *name = luaL_checkstring(state, 1);
    const auto selected = scope(state, 3, Scope::instance);
    const int type = lua_type(state, 2);
    int64_t numeric = 0;
    if (type == LUA_TNUMBER) {
      if (lua_isinteger(state, 2))
        numeric = lua_tointeger(state, 2);
      else {
        const double number = lua_tonumber(state, 2);
        // Upstream llround is undefined/domain-error outside int64. Reject
        // nonfinite/out-of-range inputs explicitly, before any narrowing.
        const long double rounded =
            std::round(static_cast<long double>(number));
        if (!std::isfinite(number) || rounded < -9223372036854775808.0L ||
            rounded >= 9223372036854775808.0L)
          return luaL_error(state, "skinvars number is outside int64 range");
        numeric = static_cast<int64_t>(rounded);
      }
    } else if (type == LUA_TBOOLEAN)
      numeric = lua_toboolean(state, 2) ? 1 : 0;
    else if (type != LUA_TSTRING)
      return luaL_error(state, "skinvars value must be a number or string");
    bool accepted;
    if (type == LUA_TSTRING)
      accepted = self(state).values_->set(
          name, std::string(lua_tostring(state, 2)), selected);
    else
      accepted = self(state).values_->set(name, numeric, selected);
    if (!accepted)
      return luaL_error(state, "skinvars storage unavailable or sequence exhausted");
    return 0;
  }
  static int remove(lua_State *state) {
    const char *name = luaL_checkstring(state, 1);
    const auto selected = scope(state, 2, Scope::instance);
    lua_pushboolean(state, self(state).values_->remove(name, selected));
    return 1;
  }
  static int on_change(lua_State *state) {
    const char *name = luaL_checkstring(state, 1);
    luaL_checktype(state, 2, LUA_TFUNCTION);
    const auto selected = scope(state, 3, Scope::fallback);
    auto &owner = self(state);
    if (owner.next_id_ == static_cast<uint64_t>(LUA_MAXINTEGER))
      return luaL_error(state, "skinvars listener identities exhausted");
    const auto id = owner.next_id_++;
    lua_pushvalue(state, 2);
    const int ref = luaL_ref(state, LUA_REGISTRYINDEX);
    owner.listeners_.emplace(
        id, Listener{name, selected, ref,
                     owner.values_->observe(owner.mailbox_, name, selected)});
    lua_pushinteger(state, id);
    return 1;
  }
  static int remove_listener(lua_State *state) {
    const auto id = luaL_checkinteger(state, 1);
    auto &owner = self(state);
    const auto found = owner.listeners_.find(id);
    if (found != owner.listeners_.end()) {
      owner.values_->unobserve(owner.mailbox_, found->second.name,
                               found->second.scope);
      luaL_unref(state, LUA_REGISTRYINDEX, found->second.ref);
      owner.listeners_.erase(found);
    }
    return 0;
  }
  std::shared_ptr<NodalSkinVariables> values_;
  std::shared_ptr<NodalSkinVariables::Mailbox> mailbox_;
  lua_State *state_ = nullptr;
  bool *failed_ = nullptr;
  uint64_t next_id_ = 1;
  std::map<uint64_t, Listener> listeners_;
};
} // namespace pulp_importer_native_nodal
