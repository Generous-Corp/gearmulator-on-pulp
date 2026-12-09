#pragma once
#include "nodal_parameter_text.hpp"
#include "nodal_rml_host_access.hpp"
#include <RmlUi/Lua/IncludeLua.h>

namespace pulp_importer_native_nodal {
struct NodalLuaParameterApi final {
  static const NodalParameterText *description(const char *name) {
    std::string_view canonical(name);
    // Retain the original importer model alias without inventing values.
    if (canonical.ends_with("_value"))
      canonical.remove_suffix(6);
    return nodal_parameter_description(canonical);
  }
  static bool validate_part(lua_State *state, int index, int current) {
    if (lua_isnoneornil(state, index))
      return true;
    if (lua_type(state, index) == LUA_TSTRING &&
        std::string_view(lua_tostring(state, index)) == "current")
      return true;
    int valid = 0;
    const auto part = lua_tointegerx(state, index, &valid);
    if (valid && part == current)
      return true;
    luaL_error(state, "part-specific parameter access is unavailable");
    return false;
  }
  static const NodalParameterText *
  checked(lua_State *state, NodalRmlHostAccess &access, int part_index) {
    const char *name = luaL_checkstring(state, 1);
    const auto *metadata = description(name);
    const auto snapshot = access.rml_snapshot();
    if (!metadata || !snapshot ||
        !validate_part(state, part_index, snapshot->part)) {
      luaL_error(state, "unknown or unavailable parameter: %s", name);
      return nullptr;
    }
    return metadata;
  }
  static int read(lua_State *state, NodalRmlHostAccess &access,
                  const NodalParameterText &metadata) {
    const auto value = access.rml_lua_read_parameter(metadata.name);
    if (!value) {
      luaL_error(state, "unavailable parameter: %s", metadata.name.data());
      return 0;
    }
    return *value;
  }
  static std::string_view text(const NodalParameterText &metadata, int value) {
    const auto display = nodal_parameter_text(metadata.name, value);
    return display ? display->second : std::string_view{};
  }
  static int get(lua_State *state, NodalRmlHostAccess &access) {
    const auto *metadata = checked(state, access, 2);
    lua_pushinteger(state, read(state, access, *metadata));
    return 1;
  }
  static int get_text(lua_State *state, NodalRmlHostAccess &access) {
    const auto *metadata = checked(state, access, 2);
    const auto display =
        nodal_parameter_text(metadata->name, read(state, access, *metadata));
    if (!display)
      return luaL_error(state, "parameter text unavailable: %s",
                        metadata->name.data());
    lua_pushlstring(state, display->second.data(), display->second.size());
    return 1;
  }
  static int get_info(lua_State *state) {
    const char *name = luaL_checkstring(state, 1);
    const auto *metadata = description(name);
    if (!metadata)
      return luaL_error(state, "unknown parameter: %s", name);
    lua_newtable(state);
    lua_pushinteger(state, metadata->minimum);
    lua_setfield(state, -2, "min");
    lua_pushinteger(state, metadata->maximum);
    lua_setfield(state, -2, "max");
    lua_pushlstring(state, metadata->name.data(), metadata->name.size());
    lua_setfield(state, -2, "name");
    lua_pushlstring(state, metadata->display.data(), metadata->display.size());
    lua_setfield(state, -2, "displayName");
    lua_pushinteger(state, metadata->default_value);
    lua_setfield(state, -2, "defaultValue");
    lua_pushboolean(state, metadata->is_bool);
    lua_setfield(state, -2, "isBool");
    lua_pushboolean(state, metadata->is_bipolar);
    lua_setfield(state, -2, "isBipolar");
    return 1;
  }
};
} // namespace pulp_importer_native_nodal
