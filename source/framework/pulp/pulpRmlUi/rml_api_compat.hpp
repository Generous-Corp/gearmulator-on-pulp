#pragma once

// The Usual Suspects fork historically exposed a per-instance CoreInstance
// API.  Pulp's admitted SDK intentionally exports the upstream RmlUi global
// API (one process-wide core, many named Contexts).  Keep the compatibility
// probe source-compatible with both graphs without declaring a second RmlUi
// target or pretending the SDK has a CoreInstance.

#include <RmlUi/Core.h>
#include <RmlUi/Lua/Lua.h>
#include <RmlUi/Lua/IncludeLua.h>
#include <RmlUi/Core/StyleSheetSpecification.h>

#if defined(PULP_RML_RUNTIME_GLOBAL_API)
namespace pulp::rml {
struct CoreInstance final { lua_State* lua_state = nullptr; };

inline bool Initialise(CoreInstance&) { return Rml::Initialise(); }
inline void Shutdown(CoreInstance& core) {
  Rml::Shutdown();
  if (core.lua_state) { lua_close(core.lua_state); core.lua_state = nullptr; }
}
inline void SetFileInterface(CoreInstance&, Rml::FileInterface* value) {
  Rml::SetFileInterface(value);
}
inline void SetSystemInterface(CoreInstance&, Rml::SystemInterface* value) {
  Rml::SetSystemInterface(value);
}
inline void SetRenderInterface(CoreInstance&, Rml::RenderInterface* value) {
  Rml::SetRenderInterface(value);
}
inline Rml::FontEngineInterface* GetFontEngineInterface(CoreInstance&) {
  return Rml::GetFontEngineInterface();
}
inline Rml::Context* CreateContext(CoreInstance&, const Rml::String& name,
                                   Rml::Vector2i dimensions) {
  return Rml::CreateContext(name, dimensions);
}
inline bool RemoveContext(CoreInstance&, const Rml::String& name) {
  return Rml::RemoveContext(name);
}
inline void InitialiseLua(CoreInstance& core) {
  core.lua_state = luaL_newstate();
  if (core.lua_state) { luaL_openlibs(core.lua_state); Rml::Lua::Initialise(core.lua_state); }
}
inline bool LoadFontFace(CoreInstance&, const Rml::String& path,
                         bool fallback, Rml::Style::FontWeight weight) {
  return Rml::LoadFontFace(path, fallback, weight);
}
inline void RegisterElementInstancer(const Rml::String& tag,
                                     Rml::ElementInstancer* instancer) {
  Rml::Factory::RegisterElementInstancer(tag, instancer);
}
inline Rml::PropertyDefinition& RegisterProperty(const Rml::String& name,
                                                  const Rml::String& value,
                                                  bool inherited) {
  return Rml::StyleSheetSpecification::RegisterProperty(name, value, inherited);
}
template <typename T>
T VariantGet(const Rml::Variant& value, CoreInstance&) {
  return value.Get<T>();
}
}  // namespace pulp::rml
#else
#include <RmlUi/Core/CoreInstance.h>
#include <RmlUi/Lua/Lua.h>
namespace pulp::rml {
using CoreInstance = Rml::CoreInstance;
inline bool Initialise(CoreInstance& core) { return Rml::Initialise(core); }
inline void Shutdown(CoreInstance& core) { Rml::Shutdown(core); }
inline void SetFileInterface(CoreInstance& core, Rml::FileInterface* value) {
  Rml::SetFileInterface(core, value);
}
inline void SetSystemInterface(CoreInstance& core, Rml::SystemInterface* value) {
  Rml::SetSystemInterface(core, value);
}
inline void SetRenderInterface(CoreInstance& core, Rml::RenderInterface* value) {
  Rml::SetRenderInterface(core, value);
}
inline Rml::FontEngineInterface* GetFontEngineInterface(CoreInstance& core) {
  return Rml::GetFontEngineInterface(core);
}
inline Rml::Context* CreateContext(CoreInstance& core, const Rml::String& name,
                                   Rml::Vector2i dimensions) {
  return Rml::CreateContext(core, name, dimensions);
}
inline bool RemoveContext(CoreInstance& core, const Rml::String& name) {
  return Rml::RemoveContext(core, name);
}
inline void InitialiseLua(CoreInstance& core) { Rml::Lua::Initialise(core); }
inline bool LoadFontFace(CoreInstance& core, const Rml::String& path,
                         bool fallback, Rml::Style::FontWeight weight) {
  return Rml::GetFontEngineInterface(core)->LoadFontFace(path, 0, fallback, weight);
}
inline void RegisterElementInstancer(const Rml::String& tag,
                                     Rml::ElementInstancer* instancer) {
  Rml::Factory::RegisterElementInstancer(tag, instancer);
}
template <typename T>
T VariantGet(const Rml::Variant& value, CoreInstance& core) {
  return value.Get<T>(core);
}
}  // namespace pulp::rml
#endif
