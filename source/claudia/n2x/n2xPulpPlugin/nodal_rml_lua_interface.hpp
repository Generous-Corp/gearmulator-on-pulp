#pragma once
#include "nodal_rml_lua_bridge.hpp"
#include "nodal_rml_lua_document.hpp"
#include "nodal_rml_lua_events.hpp"
#include "nodal_rml_lua_frame.hpp"
#include "nodal_rml_lua_lifecycle.hpp"
#include <RmlUi/Core/Factory.h>
#include <memory>
namespace pulp_importer_native_nodal {
// Concrete Lua ownership for the Pulp Backend.  The state is UI-thread-only;
// audio callbacks communicate through NodalRmlHostAccess and never enter Lua.
class NodalRmlLuaInterface final : public pulp::view::rmlui::LuaInterface,
                                   public NodalRmlLuaLifecycle {
public:
  explicit NodalRmlLuaInterface(NodalRmlHostAccess &access) : bridge_(access) {
    create_state();
  }
  ~NodalRmlLuaInterface() override { after_backend_close(); }

  bool after_backend_open(pulp::view::rmlui::AssetProvider &assets) override {
    after_backend_close();
    failed_ = false;
    create_state();
    if (!state_)
      return false;
    Rml::Lua::Initialise(state_);
    // Native bindings install Log; restore TUS host bindings afterward.
    bridge_.install(state_);
    document_instancer_ = std::make_unique<NodalLuaDocumentInstancer>(
        state_, assets, *this, failed_);
    event_instancer_ =
        std::make_unique<NodalLuaEventInstancer>(state_, failed_);
    Rml::Factory::RegisterElementInstancer("body", document_instancer_.get());
    Rml::Factory::RegisterEventListenerInstancer(event_instancer_.get());
    if (!event_instancer_->install_dynamic_routes())
      failed_ = true;
    return !failed_;
  }
  void after_backend_close() noexcept override {
    // Rml::Shutdown has already released documents and listener references.
    frame_events_.reset();
    document_instancer_.reset();
    event_instancer_.reset();
    if (state_) {
      bridge_.uninstall();
      NodalLuaProtectedCall::destroy(state_);
      state_ = nullptr;
    }
  }
  bool script_failed() const noexcept override { return failed_; }
  void dispatch_frame() override {
    if (!failed_ && state_) {
      NodalLuaProtectedCall frame_budget(state_);
      bridge_.dispatch_frame();
    }
  }

  bool wants_render_frame(Rml::Context *context) const override {
    return !failed_ && NodalLuaFrameEvents::listening(context);
  }
  void render_frame(Rml::Context *context, double time) override {
    if (failed_ || !state_)
      return;
    NodalLuaProtectedCall frame_budget(state_);
    frame_events_.dispatch(context, time);
  }

  pulp::view::rmlui::Status load(std::string_view source,
                                 std::string_view source_name) override {
    if (failed_ || state_ == nullptr || source.empty())
      return pulp::view::rmlui::Status::rejected;
    if (luaL_loadbuffer(state_, source.data(), source.size(),
                        std::string(source_name).c_str()) != LUA_OK)
      return reject_lua_error();
    return NodalLuaProtectedCall::run(state_, 0, 0) == LUA_OK && !failed_
               ? pulp::view::rmlui::Status::ok
               : reject_lua_error();
  }

  pulp::view::rmlui::Status dispatch(std::string_view callback) override {
    if (failed_ || state_ == nullptr || callback.empty())
      return pulp::view::rmlui::Status::rejected;
    std::string name(callback);
    if (const auto paren = name.find('('); paren != std::string::npos)
      name.resize(paren);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
      name.pop_back();
    if (name.empty())
      return pulp::view::rmlui::Status::rejected;
    lua_getglobal(state_, name.c_str());
    if (!lua_isfunction(state_, -1)) {
      lua_pop(state_, 1);
      return pulp::view::rmlui::Status::rejected;
    }
    return NodalLuaProtectedCall::run(state_, 0, 0) == LUA_OK && !failed_
               ? pulp::view::rmlui::Status::ok
               : reject_lua_error();
  }

private:
  pulp::view::rmlui::Status reject_lua_error() noexcept {
    if (state_ != nullptr && lua_gettop(state_) > 0)
      lua_pop(state_, 1);
    failed_ = true;
    return pulp::view::rmlui::Status::rejected;
  }

  void create_state() {
    state_ = luaL_newstate();
    if (state_) {
      open_nodal_safe_libraries(state_);
      bridge_.install(state_);
      bridge_.set_failure_latch(&failed_);
    }
  }
  NodalLuaFrameEvents frame_events_;
  bool failed_ = false;
  std::unique_ptr<NodalLuaDocumentInstancer> document_instancer_;
  std::unique_ptr<NodalLuaEventInstancer> event_instancer_;
  lua_State *state_ = nullptr;
  NodalRmlLuaBridge bridge_;
};

} // namespace pulp_importer_native_nodal
