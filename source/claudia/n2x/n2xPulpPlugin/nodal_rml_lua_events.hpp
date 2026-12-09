#pragma once
#include "nodal_rml_lua_sandbox.hpp"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/EventListenerInstancer.h>
#include <RmlUi/Lua.h>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {
// Native RmlUi's Interpreter installs its own hook and does not return errors
// to the host. All supported event entry points use our bounded call instead.
class NodalLuaEventListener final : public Rml::EventListener {
public:
  NodalLuaEventListener(lua_State *state, bool &failed, Rml::Element *element,
                        int function_ref)
      : state_(state), failed_(failed), element_(element), ref_(function_ref) {}
  ~NodalLuaEventListener() override {
    luaL_unref(state_, LUA_REGISTRYINDEX, ref_);
  }
  void OnDetach(Rml::Element *) override { delete this; }
  void ProcessEvent(Rml::Event &event) override {
    if (failed_)
      return;
    // A handler may remove its own element; do not access this after pcall.
    auto *state = state_;
    auto *failed = &failed_;
    const int top = lua_gettop(state);
    lua_getglobal(state, "document");
    const int previous_document = luaL_ref(state, LUA_REGISTRYINDEX);
    auto *document = element_ ? element_->GetOwnerDocument() : nullptr;
    if (!document && event.GetTargetElement())
      document = event.GetTargetElement()->GetOwnerDocument();
    Rml::Lua::LuaType<Rml::ElementDocument>::push(state, document, false);
    lua_setglobal(state, "document");
    lua_rawgeti(state, LUA_REGISTRYINDEX, ref_);
    Rml::Lua::LuaType<Rml::Event>::push(state, &event, false);
    Rml::Lua::LuaType<Rml::Element>::push(state, element_, false);
    Rml::Lua::LuaType<Rml::ElementDocument>::push(state, document, false);
    if (NodalLuaProtectedCall::run(state, 3, 0) != LUA_OK)
      *failed = true;
    lua_rawgeti(state, LUA_REGISTRYINDEX, previous_document);
    lua_setglobal(state, "document");
    luaL_unref(state, LUA_REGISTRYINDEX, previous_document);
    lua_settop(state, top);
  }

private:
  lua_State *state_;
  bool &failed_;
  Rml::Element *element_;
  int ref_;
};

class NodalLuaEventInstancer final : public Rml::EventListenerInstancer {
public:
  NodalLuaEventInstancer(lua_State *state, bool &failed)
      : state_(state), failed_(failed) {}
  Rml::EventListener *InstanceEventListener(const Rml::String &source,
                                            Rml::Element *element) override {
    if (failed_)
      return nullptr;
    const int top = lua_gettop(state_);
    const std::string chunk =
        "return function(event,element,document) " + source + " end";
    if (luaL_loadbuffer(state_, chunk.data(), chunk.size(), "@skin-event") !=
            LUA_OK ||
        NodalLuaProtectedCall::run(state_, 0, 1) != LUA_OK) {
      failed_ = true;
      lua_settop(state_, top);
      return nullptr;
    }
    const int ref = luaL_ref(state_, LUA_REGISTRYINDEX);
    return new NodalLuaEventListener(state_, failed_, element, ref);
  }

  // Derived method tables copy Element's methods at registration. Patch every
  // registered table before any user script can retain a stock entry point.
  bool install_dynamic_routes() {
    for (const auto *name : class_names) {
      lua_getglobal(state_, name);
      if (!lua_istable(state_, -1)) {
        lua_pop(state_, 1);
        return false;
      }
      lua_pushlightuserdata(state_, this);
      lua_pushstring(state_, name);
      lua_pushcclosure(state_, &add_listener, 2);
      lua_setfield(state_, -2, "AddEventListener");
      lua_pop(state_, 1);
    }
    // Lua custom instancers call the stock Interpreter. Reject this optional
    // extension explicitly until an equally protected implementation exists.
    lua_getglobal(state_, "ElementInstancer");
    if (lua_istable(state_, -1)) {
      lua_pushcfunction(state_, &unsupported_instancer);
      lua_setfield(state_, -2, "new");
    }
    lua_pop(state_, 1);
    return true;
  }

private:
  static constexpr const char *class_names[] = {"Element",
                                                "Document",
                                                "ElementText",
                                                "ElementForm",
                                                "ElementFormControl",
                                                "ElementFormControlInput",
                                                "ElementFormControlSelect",
                                                "ElementFormControlTextArea",
                                                "ElementTabSet",
                                                "Context"};
  static Rml::Element *check_element(lua_State *state, int index) {
    for (const auto *name : class_names) {
      if (std::string_view(name) == "Context")
        continue;
      auto **ptr =
          static_cast<Rml::Element **>(luaL_testudata(state, index, name));
      if (ptr && *ptr)
        return *ptr;
    }
    luaL_error(state, "expected live RmlUi element");
    return nullptr;
  }
  static int unsupported_instancer(lua_State *state) {
    return luaL_error(state, "Lua custom element instancers are not supported");
  }
  static int add_listener(lua_State *state) {
    auto *self = static_cast<NodalLuaEventInstancer *>(
        lua_touserdata(state, lua_upvalueindex(1)));
    if (self->failed_)
      return luaL_error(state, "skin script failed");
    const char *type = lua_tostring(state, lua_upvalueindex(2));
    // Unlike LuaType::check (which only casts userdata), verify the exact
    // receiver metatable captured when installing this class's method.
    auto **receiver = static_cast<void **>(luaL_checkudata(state, 1, type));
    if (!receiver || !*receiver)
      return luaL_error(state, "invalid listener receiver");
    const char *event = luaL_checkstring(state, 2);
    const int kind = lua_type(state, 3);
    if (kind != LUA_TFUNCTION && kind != LUA_TSTRING)
      return luaL_error(state, "listener must be a function or string");
    const bool context = std::string_view(type) == "Context";
    auto *element = context ? nullptr : static_cast<Rml::Element *>(*receiver);
    if (context && !lua_isnoneornil(state, 4)) {
      element = check_element(state, 4);
    }
    const bool capture = lua_toboolean(state, context ? 5 : 4);
    Rml::EventListener *listener = nullptr;
    if (kind == LUA_TFUNCTION) {
      lua_pushvalue(state, 3);
      listener = new NodalLuaEventListener(state, self->failed_, element,
                                           luaL_ref(state, LUA_REGISTRYINDEX));
    } else {
      listener = self->InstanceEventListener(lua_tostring(state, 3), element);
    }
    if (listener) {
      if (element)
        element->AddEventListener(event, listener, capture);
      else
        static_cast<Rml::Context *>(*receiver)->AddEventListener(
            event, listener, capture);
    }
    return 0;
  }
  lua_State *state_;
  bool &failed_;
};
} // namespace pulp_importer_native_nodal
