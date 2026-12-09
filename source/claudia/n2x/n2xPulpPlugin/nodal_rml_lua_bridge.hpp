#pragma once
#include "nodal_rml_lua_sandbox.hpp"

#include "nodal_rml_host_access.hpp"
#include "nodal_rml_lua_parameter_api.hpp"
#include "nodal_rml_lua_skinvars.hpp"
#include <RmlUi/Lua/IncludeLua.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace pulp_importer_native_nodal {

// Minimal source-compatible Lua surface backed by the authoritative native
// seam. Unknown parameters and actions fail as Lua errors; no fixture values
// are installed. The bridge is private to the opt-in RmlUi probe.
class NodalRmlLuaBridge final {
public:
  explicit NodalRmlLuaBridge(NodalRmlHostAccess &access)
      : access_(access), skin_variables_(access.rml_skin_variables()) {}

  void set_failure_latch(bool *failed) {
    failed_ = failed;
    skin_variables_.set_failure_latch(failed);
  }
  bool failed() const { return failed_ && *failed_; }

  void install(lua_State *state) {
    state_ = state;
    if (const auto snapshot = access_.rml_snapshot()) {
      last_part_ = snapshot->part;
    }
    lua_pushlightuserdata(state, this);
    lua_setfield(state, LUA_REGISTRYINDEX, registry_key);
    lua_newtable(state);
    lua_pushcfunction(state, &get);
    lua_setfield(state, -2, "get");
    lua_pushcfunction(state, &get_text);
    lua_setfield(state, -2, "getText");
    lua_pushcfunction(state, &get_info);
    lua_setfield(state, -2, "getInfo");
    lua_pushcfunction(state, &on_change);
    lua_setfield(state, -2, "onChange");
    lua_pushcfunction(state, &remove_listener);
    lua_setfield(state, -2, "removeListener");
    lua_pushcfunction(state, &on_part_changed);
    lua_setfield(state, -2, "onPartChanged");
    lua_pushcfunction(state, &set);
    lua_setfield(state, -2, "set");
    lua_pushcfunction(state, &current_part);
    lua_setfield(state, -2, "getCurrentPart");
    lua_setglobal(state, "params");

    lua_newtable(state);
    lua_pushcfunction(state, &midi_on_note_on);
    lua_setfield(state, -2, "onNoteOn");
    lua_pushcfunction(state, &midi_on_note_off);
    lua_setfield(state, -2, "onNoteOff");
    lua_pushcfunction(state, &midi_remove_listener);
    lua_setfield(state, -2, "removeListener");
    lua_setglobal(state, "midi");

    skin_variables_.install(state, failed_);

    lua_newtable(state);
    lua_newtable(state);
    lua_pushinteger(state, static_cast<lua_Integer>(NodalRmlLogType::Always));
    lua_setfield(state, -2, "always");
    lua_pushinteger(state, static_cast<lua_Integer>(NodalRmlLogType::Error));
    lua_setfield(state, -2, "error");
    lua_pushinteger(state, static_cast<lua_Integer>(NodalRmlLogType::Warning));
    lua_setfield(state, -2, "warning");
    lua_pushinteger(state, static_cast<lua_Integer>(NodalRmlLogType::Info));
    lua_setfield(state, -2, "info");
    lua_pushinteger(state, static_cast<lua_Integer>(NodalRmlLogType::Debug));
    lua_setfield(state, -2, "debug");
    lua_setfield(state, -2, "logtype");
    lua_pushcfunction(state, &log_message);
    lua_setfield(state, -2, "Message");
    lua_setglobal(state, "Log");
  }

  void uninstall() {
    if (!state_)
      return;
    for (auto &listener : listeners_) {
      if (listener.ref != LUA_NOREF)
        luaL_unref(state_, LUA_REGISTRYINDEX, listener.ref);
      listener.ref = LUA_NOREF;
      listener.id = 0;
    }
    for (auto &listener : part_listeners_) {
      if (listener.ref != LUA_NOREF)
        luaL_unref(state_, LUA_REGISTRYINDEX, listener.ref);
      listener.ref = LUA_NOREF;
      listener.id = 0;
    }
    for (auto &listener : midi_listeners_) {
      if (listener.ref != LUA_NOREF)
        luaL_unref(state_, LUA_REGISTRYINDEX, listener.ref);
      listener.ref = LUA_NOREF;
      listener.id = 0;
    }
    skin_variables_.uninstall();
    lua_pushnil(state_);
    lua_setfield(state_, LUA_REGISTRYINDEX, registry_key);
    lua_pushnil(state_);
    lua_setglobal(state_, "params");
    lua_pushnil(state_);
    lua_setglobal(state_, "midi");
    lua_pushnil(state_);
    lua_setglobal(state_, "skinvars");
    lua_pushnil(state_);
    lua_setglobal(state_, "Log");
    state_ = nullptr;
    pending_parameter_read_ = pending_parameter_count_ = 0;
  }

private:
  static constexpr const char *registry_key = "pulp.nodal.rml.lua_bridge";
  static constexpr std::size_t kMaxLogMessageBytes = 4096;

  static NodalRmlLuaBridge *current(lua_State *state) {
    lua_getfield(state, LUA_REGISTRYINDEX, registry_key);
    auto *bridge = static_cast<NodalRmlLuaBridge *>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return bridge;
  }

  static int get(lua_State *state) {
    auto *bridge = current(state);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    return NodalLuaParameterApi::get(state, bridge->access_);
  }
  static int get_text(lua_State *state) {
    auto *bridge = current(state);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    return NodalLuaParameterApi::get_text(state, bridge->access_);
  }
  static int get_info(lua_State *state) {
    return NodalLuaParameterApi::get_info(state);
  }
  static int set(lua_State *state) {
    auto *bridge = current(state);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    const auto *metadata =
        NodalLuaParameterApi::checked(state, bridge->access_, 3);
    const auto raw = luaL_checkinteger(state, 2);
    const int before =
        NodalLuaParameterApi::read(state, bridge->access_, *metadata);
    // Match the source parameter's clampValue before narrowing Lua's integer.
    const int value = static_cast<int>(
        std::clamp(raw, static_cast<lua_Integer>(metadata->minimum),
                   static_cast<lua_Integer>(metadata->maximum)));
    if (!bridge->access_.rml_lua_write_parameter(metadata->name, value))
      return luaL_error(state, "parameter write rejected");
    if (NodalLuaParameterApi::read(state, bridge->access_, *metadata) != value)
      return luaL_error(state, "parameter write readback mismatch");
    if (before != value && !bridge->enqueue_parameter(*metadata, value))
      return luaL_error(state, "parameter callback queue capacity exceeded");
    return 0; // Exact source API: no return values.
  }

  static int current_part(lua_State *state) {
    auto *bridge = current(state);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    const auto snapshot = bridge->access_.rml_snapshot();
    lua_pushinteger(state, snapshot ? snapshot->part : -1);
    return 1;
  }

  static int log_message(lua_State *state) {
    auto *bridge = current(state);
    const auto level = luaL_checkinteger(state, 1);
    luaL_checktype(state, 2, LUA_TSTRING);
    size_t length = 0;
    const auto *message = luaL_checklstring(state, 2, &length);
    if (!bridge)
      return luaL_error(state, "Log unavailable");
    if (level < static_cast<lua_Integer>(NodalRmlLogType::Always) ||
        level > static_cast<lua_Integer>(NodalRmlLogType::Debug))
      return luaL_error(state, "invalid Log type");
    if (length > kMaxLogMessageBytes)
      return luaL_error(state, "Log message exceeds %d bytes",
                        static_cast<int>(kMaxLogMessageBytes));
    bridge->access_.rml_log(static_cast<NodalRmlLogType>(level),
                            std::string_view(message, length));
    return 0;
  }

  struct Listener final {
    uint32_t id = 0;
    int ref = LUA_NOREF;
    bool current_part = false;
    const NodalParameterText *metadata = nullptr;
    int part = -1;
    int last_value = 0;
  };

  static constexpr std::size_t kMaxPartListeners = 8;

  struct PartListener final {
    uint32_t id = 0;
    int ref = LUA_NOREF;
  };

  static constexpr std::size_t kMaxListeners = 16;

  static int on_change(lua_State *state) {
    auto *bridge = current(state);
    const auto *name = luaL_checkstring(state, 1);
    luaL_checktype(state, 2, LUA_TFUNCTION);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    const auto *metadata =
        NodalLuaParameterApi::checked(state, bridge->access_, 3);
    const int value =
        NodalLuaParameterApi::read(state, bridge->access_, *metadata);
    const auto snapshot = bridge->access_.rml_snapshot();
    if (!snapshot)
      return luaL_error(state, "parameter model became unavailable");
    Listener *slot = nullptr;
    for (auto &listener : bridge->listeners_) {
      if (listener.ref == LUA_NOREF) {
        slot = &listener;
        break;
      }
    }
    if (!slot)
      return luaL_error(state, "parameter listener capacity exceeded");
    lua_pushvalue(state, 2);
    slot->ref = luaL_ref(state, LUA_REGISTRYINDEX);
    slot->id = bridge->next_listener_id_++;
    if (slot->id == 0)
      slot->id = bridge->next_listener_id_++;
    slot->current_part =
        lua_isnoneornil(state, 3) ||
        (lua_isstring(state, 3) &&
         std::string_view(lua_tostring(state, 3)) == "current");
    slot->metadata = metadata;
    slot->part = snapshot->part;
    slot->last_value = value;
    lua_pushinteger(state, slot->id);
    return 1;
  }

  static int on_part_changed(lua_State *state) {
    auto *bridge = current(state);
    luaL_checktype(state, 1, LUA_TFUNCTION);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    PartListener *slot = nullptr;
    for (auto &listener : bridge->part_listeners_) {
      if (listener.ref == LUA_NOREF) {
        slot = &listener;
        break;
      }
    }
    if (!slot)
      return luaL_error(state, "part listener capacity exceeded");
    lua_pushvalue(state, 1);
    slot->ref = luaL_ref(state, LUA_REGISTRYINDEX);
    slot->id = bridge->next_listener_id_++;
    if (slot->id == 0)
      slot->id = bridge->next_listener_id_++;
    lua_pushinteger(state, slot->id);
    return 1;
  }

  static int remove_listener(lua_State *state) {
    auto *bridge = current(state);
    const auto id = luaL_checkinteger(state, 1);
    if (!bridge)
      return luaL_error(state, "params unavailable");
    for (auto &listener : bridge->listeners_) {
      if (listener.id == id && listener.ref != LUA_NOREF) {
        luaL_unref(state, LUA_REGISTRYINDEX, listener.ref);
        listener.ref = LUA_NOREF;
        listener.id = 0;
        break;
      }
    }
    for (auto &listener : bridge->part_listeners_) {
      if (listener.id == id && listener.ref != LUA_NOREF) {
        luaL_unref(state, LUA_REGISTRYINDEX, listener.ref);
        listener.ref = LUA_NOREF;
        listener.id = 0;
        break;
      }
    }
    return 0;
  }

  struct ParameterEvent {
    uint32_t listener_id = 0;
    int listener_ref = LUA_NOREF;
    const NodalParameterText *metadata = nullptr;
    int value = 0;
  };
  static constexpr std::size_t kMaxPendingParameters = 256;
  bool enqueue(Listener &listener, int value) {
    if (pending_parameter_count_ == pending_parameters_.size()) {
      if (failed_)
        *failed_ = true;
      return false;
    }
    const auto index = (pending_parameter_read_ + pending_parameter_count_) %
                       pending_parameters_.size();
    pending_parameters_[index] = {listener.id, listener.ref, listener.metadata,
                                  value};
    ++pending_parameter_count_;
    listener.last_value = value;
    return true;
  }
  bool enqueue_parameter(const NodalParameterText &metadata, int value) {
    const auto snapshot = access_.rml_snapshot();
    if (!snapshot)
      return false;
    for (auto &listener : listeners_) {
      if (listener.ref != LUA_NOREF && listener.metadata == &metadata &&
          (listener.current_part || listener.part == snapshot->part) &&
          !enqueue(listener, value))
        return false;
    }
    return true;
  }
  void dispatch_parameters() {
    // Snapshot the batch. Writes from a callback are deferred to the next UI
    // dispatch, matching the source's asynchronous listener delivery.
    const auto count = pending_parameter_count_;
    for (std::size_t i = 0; i < count && !failed(); ++i) {
      const auto event = pending_parameters_[pending_parameter_read_];
      pending_parameter_read_ =
          (pending_parameter_read_ + 1) % pending_parameters_.size();
      --pending_parameter_count_;
      auto *listener = static_cast<Listener *>(nullptr);
      for (auto &candidate : listeners_)
        if (candidate.id == event.listener_id &&
            candidate.ref == event.listener_ref) {
          listener = &candidate;
          break;
        }
      if (!listener)
        continue;
      const auto text =
          NodalLuaParameterApi::text(*event.metadata, event.value);
      lua_rawgeti(state_, LUA_REGISTRYINDEX, event.listener_ref);
      lua_pushinteger(state_, event.value);
      lua_pushlstring(state_, text.data(), text.size());
      if (NodalLuaProtectedCall::run(state_, 2, 0) != LUA_OK) {
        if (failed_)
          *failed_ = true;
        lua_pop(state_, 1);
        if (listener->id == event.listener_id &&
            listener->ref == event.listener_ref) {
          luaL_unref(state_, LUA_REGISTRYINDEX, listener->ref);
          listener->ref = LUA_NOREF;
          listener->id = 0;
        }
      }
    }
  }

  void notify_part_changed(int part) {
    if (!state_ || failed())
      return;
    std::array<PartListener, kMaxPartListeners> pending{};
    std::size_t pending_count = 0;
    for (const auto &listener : part_listeners_) {
      if (listener.ref != LUA_NOREF)
        pending[pending_count++] = listener;
    }
    for (std::size_t i = 0; i < pending_count && !failed(); ++i) {
      PartListener *listener = nullptr;
      for (auto &current : part_listeners_) {
        if (current.id == pending[i].id && current.ref == pending[i].ref) {
          listener = &current;
          break;
        }
      }
      if (!listener)
        continue;
      lua_rawgeti(state_, LUA_REGISTRYINDEX, listener->ref);
      lua_pushinteger(state_, part);
      if (NodalLuaProtectedCall::run(state_, 1, 0) != LUA_OK) {
        if (failed_)
          *failed_ = true;
        lua_pop(state_, 1);
        if (listener->id == pending[i].id && listener->ref == pending[i].ref) {
          luaL_unref(state_, LUA_REGISTRYINDEX, listener->ref);
          listener->ref = LUA_NOREF;
          listener->id = 0;
        }
      }
    }
  }

public:
  // Called from the UI frame boundary. This is the only place where current
  // part rebinding and Lua callbacks are performed; audio never enters Lua.
  std::size_t dispatch_frame(std::size_t max_events = 32) {
    if (!state_ || failed())
      return 0;
    const auto snapshot = access_.rml_snapshot();
    if (snapshot) {
      const bool part_changed = last_part_ != snapshot->part;
      last_part_ = snapshot->part;
      for (auto &listener : listeners_) {
        if (listener.ref == LUA_NOREF ||
            (!listener.current_part && listener.part != snapshot->part))
          continue;
        const auto value =
            access_.rml_lua_read_parameter(listener.metadata->name);
        if (value && *value != listener.last_value)
          enqueue(listener, *value);
        if (listener.current_part)
          listener.part = snapshot->part;
      }
      dispatch_parameters();
      if (part_changed)
        notify_part_changed(last_part_);
    }
    skin_variables_.dispatch();
    return dispatch_midi(max_events);
  }

public:
  // The host/UI tick calls this after audio has published note events. Lua is
  // never invoked from the audio callback.
  std::size_t dispatch_midi(std::size_t max_events = 32) {
    if (!state_ || failed())
      return 0;
    std::size_t dispatched = 0;
    while (dispatched < max_events && !failed()) {
      const auto event = access_.rml_poll_midi_note();
      if (!event)
        break;
      ++dispatched;
      std::array<MidiListener, kMaxMidiListeners> pending{};
      std::size_t pending_count = 0;
      for (const auto &listener : midi_listeners_) {
        if (listener.ref != LUA_NOREF)
          pending[pending_count++] = listener;
      }
      for (std::size_t i = 0; i < pending_count && !failed(); ++i) {
        MidiListener *listener = nullptr;
        for (auto &current : midi_listeners_) {
          if (current.id == pending[i].id && current.ref == pending[i].ref) {
            listener = &current;
            break;
          }
        }
        if (!listener || listener->note_on != event->note_on)
          continue;
        lua_rawgeti(state_, LUA_REGISTRYINDEX, listener->ref);
        lua_pushinteger(state_, event->note);
        if (event->note_on)
          lua_pushinteger(state_, event->velocity);
        lua_pushinteger(state_, event->channel);
        const int args = event->note_on ? 3 : 2;
        if (NodalLuaProtectedCall::run(state_, args, 0) != LUA_OK) {
          if (failed_)
            *failed_ = true;
          lua_pop(state_, 1);
          // A callback may remove this listener and reuse its slot before
          // raising. Never tear down the replacement listener in that case.
          if (listener->id == pending[i].id &&
              listener->ref == pending[i].ref) {
            luaL_unref(state_, LUA_REGISTRYINDEX, listener->ref);
            listener->ref = LUA_NOREF;
            listener->id = 0;
          }
        }
      }
    }
    return dispatched;
  }

private:
  struct MidiListener final {
    uint32_t id = 0;
    int ref = LUA_NOREF;
    bool note_on = false;
  };

  static constexpr std::size_t kMaxMidiListeners = 16;
  static int midi_register(lua_State *state, bool note_on) {
    auto *bridge = current(state);
    luaL_checktype(state, 1, LUA_TFUNCTION);
    if (!bridge)
      return luaL_error(state, "midi unavailable");
    MidiListener *slot = nullptr;
    for (auto &listener : bridge->midi_listeners_) {
      if (listener.ref == LUA_NOREF) {
        slot = &listener;
        break;
      }
    }
    if (!slot)
      return luaL_error(state, "midi listener capacity exceeded");
    lua_pushvalue(state, 1);
    slot->ref = luaL_ref(state, LUA_REGISTRYINDEX);
    slot->note_on = note_on;
    slot->id = bridge->next_midi_listener_id_++;
    if (slot->id == 0)
      slot->id = bridge->next_midi_listener_id_++;
    lua_pushinteger(state, slot->id);
    return 1;
  }

  static int midi_on_note_on(lua_State *state) {
    return midi_register(state, true);
  }
  static int midi_on_note_off(lua_State *state) {
    return midi_register(state, false);
  }

  static int midi_remove_listener(lua_State *state) {
    auto *bridge = current(state);
    const auto id = luaL_checkinteger(state, 1);
    if (!bridge)
      return luaL_error(state, "midi unavailable");
    for (auto &listener : bridge->midi_listeners_) {
      if (listener.id == id && listener.ref != LUA_NOREF) {
        luaL_unref(state, LUA_REGISTRYINDEX, listener.ref);
        listener.ref = LUA_NOREF;
        listener.id = 0;
        break;
      }
    }
    // The source Lua API is a command-style operation and returns no value.
    // Keep that result shape so scripts cannot accidentally depend on the
    // importer-owned bookkeeping result.
    return 0;
  }

  NodalRmlHostAccess &access_;
  NodalLuaSkinVariables skin_variables_;
  lua_State *state_ = nullptr;
  bool *failed_ = nullptr;
  std::array<Listener, kMaxListeners> listeners_{};
  uint32_t next_listener_id_ = 1;
  std::array<PartListener, kMaxPartListeners> part_listeners_{};
  std::array<MidiListener, kMaxMidiListeners> midi_listeners_{};
  uint32_t next_midi_listener_id_ = 1;
  int last_part_ = -1;
  std::array<ParameterEvent, kMaxPendingParameters> pending_parameters_{};
  std::size_t pending_parameter_read_ = 0, pending_parameter_count_ = 0;
};

} // namespace pulp_importer_native_nodal
