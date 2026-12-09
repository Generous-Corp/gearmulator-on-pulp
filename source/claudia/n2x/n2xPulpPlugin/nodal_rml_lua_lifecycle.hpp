#pragma once
#include <pulp/view/rmlui_backend.hpp>
namespace Rml {
class Context;
}
namespace pulp_importer_native_nodal {
// Optional importer capability; synthetic LuaInterface providers need not own
// the native plugin. The backend must close before the Lua state is destroyed.
class NodalRmlLuaLifecycle {
public:
  virtual ~NodalRmlLuaLifecycle() = default;
  virtual bool after_backend_open(pulp::view::rmlui::AssetProvider &) = 0;
  virtual void after_backend_close() noexcept = 0;
  virtual void dispatch_frame() {}
  virtual bool wants_render_frame(Rml::Context *) const { return false; }
  virtual void render_frame(Rml::Context *, double) {}
  virtual bool script_failed() const noexcept = 0;
};
} // namespace pulp_importer_native_nodal
