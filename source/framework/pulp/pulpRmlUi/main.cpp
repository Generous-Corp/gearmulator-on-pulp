#include "rml_api_compat.hpp"
#include <RmlUi/Lua/IncludeLua.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/FontEngineInterface.h>
#include <png.h>

#include "frame_recorder.hpp"
#include "compat_element.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace {
class FileProvider final : public Rml::FileInterface {
public:
  FileProvider(pulp::rml::CoreInstance& core, std::filesystem::path root)
      : FileProvider(core, std::vector<std::filesystem::path>{std::move(root)}) {}
  FileProvider(pulp::rml::CoreInstance& core, std::vector<std::filesystem::path> roots)
      : Rml::FileInterface() {
    for (auto& root : roots)
      roots_.push_back(std::filesystem::weakly_canonical(std::move(root)));
  }
  FileProvider(pulp::rml::CoreInstance& core, std::vector<std::filesystem::path> roots,
               bool ordered_precedence)
      : FileProvider(core, std::move(roots)) {
    ordered_precedence_ = ordered_precedence;
  }
  Rml::FileHandle Open(const Rml::String& path) override {
    const auto relative = std::filesystem::path(std::string(path));
    if (relative.empty() || relative.is_absolute())
      return 0;
    std::vector<std::filesystem::path> candidates{relative};
    // Gearmulator's shared patch-manager RML requests folder-open.png while
    // its authorized binary-data source names the same asset pm-add-folder.png.
    // Preserve the authored path and apply this one explicit compatibility
    // alias at the provider boundary instead of rewriting the skin package.
    if (relative == std::filesystem::path("folder-open.png"))
      candidates.emplace_back("pm-add-folder.png");
    std::vector<std::filesystem::path> matches;
    for (const auto& root : roots_) {
      for (const auto& candidate : candidates) {
        std::error_code ec;
        const auto p = std::filesystem::weakly_canonical(root / candidate, ec);
        if (!ec && IsWithinRoot(p, root) && std::filesystem::is_regular_file(p)) {
          matches.push_back(p);
          break;
        }
      }
    }
    // Shared roots must not make logical-path resolution depend on ordering.
    if (matches.empty() || (!ordered_precedence_ && matches.size() != 1)) return 0;
    auto f = std::make_unique<std::ifstream>(matches.front(), std::ios::binary);
    if (!*f) return 0;
    return reinterpret_cast<Rml::FileHandle>(f.release());
  }
  void Close(Rml::FileHandle file) override { delete reinterpret_cast<std::ifstream*>(file); }
  size_t Read(void* buffer, size_t size, Rml::FileHandle file) override {
    auto& f = *reinterpret_cast<std::ifstream*>(file);
    f.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
    return static_cast<size_t>(f.gcount());
  }
  bool Seek(Rml::FileHandle file, long offset, int origin) override {
    auto& f = *reinterpret_cast<std::ifstream*>(file);
    const auto way = origin == SEEK_SET ? std::ios::beg : origin == SEEK_END ? std::ios::end : std::ios::cur;
    f.clear(); f.seekg(offset, way); return static_cast<bool>(f);
  }
  size_t Tell(Rml::FileHandle file) override { return static_cast<size_t>(reinterpret_cast<std::ifstream*>(file)->tellg()); }
  bool CanOpen(const std::filesystem::path& path) {
    const auto file = Open(path.generic_string());
    if (!file) return false;
    Close(file);
    return true;
  }
  std::optional<std::vector<Rml::byte>> ReadAll(std::string_view logical_path) {
    const auto file = Open(Rml::String(logical_path));
    if (!file) return std::nullopt;
    std::vector<Rml::byte> bytes;
    std::array<char, 8192> chunk{};
    for (;;) {
      const auto count = Read(chunk.data(), chunk.size(), file);
      if (count == 0) break;
      bytes.insert(bytes.end(), reinterpret_cast<Rml::byte*>(chunk.data()),
                   reinterpret_cast<Rml::byte*>(chunk.data()) + count);
    }
    Close(file);
    return bytes;
  }
private: std::vector<std::filesystem::path> roots_;
  bool ordered_precedence_ = false;
  static bool IsWithinRoot(const std::filesystem::path& path,
                           const std::filesystem::path& root) {
    auto root_it = root.begin();
    auto path_it = path.begin();
    for (; root_it != root.end() && path_it != path.end(); ++root_it, ++path_it)
      if (*root_it != *path_it) return false;
    return root_it == root.end();
  }
};

class System final : public Rml::SystemInterface {
public:
  explicit System(pulp::rml::CoreInstance&) : Rml::SystemInterface() {}
  double GetElapsedTime() override {
    using clock = std::chrono::steady_clock;
    if (!start_) start_ = clock::now();
    return std::chrono::duration<double>(clock::now() - *start_).count();
  }
  bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
    // RmlUi can continue layout after a missing resource or other warning. A
    // probe must fail closed rather than treating geometry-only output as
    // compatibility. Keep all non-informational diagnostics; keyword matching
    // is intentionally avoided because messages and capitalization can drift.
    if (type != Rml::Log::LT_INFO && type != Rml::Log::LT_DEBUG)
      diagnostics_.push_back(std::to_string(static_cast<int>(type)) + ": " +
                             std::string(message));
    return true;
  }
  bool HasBlockingDiagnostics() const { return !diagnostics_.empty(); }
  const std::vector<std::string>& diagnostics() const { return diagnostics_; }
private:
  std::optional<std::chrono::steady_clock::time_point> start_;
  std::vector<std::string> diagnostics_;
};

struct FixtureModel {
  float cutoff = 0.25F;
  int sync = 0;
  int waveform = 0;
  int lfo2_dest = 0;
  int lfo2_dest_value = 0;
};

struct PatchManagerModel {
  int selected_row = -1;
  Rml::String selected_name;
  Rml::String patch_name;
  Rml::String patch_datasource;
  Rml::String patch_categories;
  Rml::String patch_tags;
  Rml::String status;
};

class LuaBridge final {
public:
  static constexpr int kCallbackInstructionBudget = 100000;
  LuaBridge(FixtureModel& model, Rml::DataModelHandle& handle)
      : model_(model), handle_(handle) {}

  void Install(lua_State* state) {
    state_ = state;
    lua_pushlightuserdata(state, this);
    lua_setfield(state, LUA_REGISTRYINDEX, registry_key);

    lua_newtable(state);
    lua_pushcfunction(state, &ParamsGet);
    lua_setfield(state, -2, "get");
    lua_pushcfunction(state, &ParamsSet);
    lua_setfield(state, -2, "set");
    lua_pushcfunction(state, &ParamsGetInfo);
    lua_setfield(state, -2, "getInfo");
    lua_pushcfunction(state, &ParamsGetText);
    lua_setfield(state, -2, "getText");
    lua_pushcfunction(state, &ParamsGetCurrentPart);
    lua_setfield(state, -2, "getCurrentPart");
    lua_setglobal(state, "params");

    lua_newtable(state);
    lua_pushcfunction(state, &SkinVarsGet);
    lua_setfield(state, -2, "get");
    lua_pushcfunction(state, &SkinVarsSet);
    lua_setfield(state, -2, "set");
    lua_setglobal(state, "skinvars");

    lua_newtable(state);
    lua_pushcfunction(state, &MidiOnNoteOn);
    lua_setfield(state, -2, "onNoteOn");
    lua_pushcfunction(state, &MidiOnNoteOff);
    lua_setfield(state, -2, "onNoteOff");
    lua_pushcfunction(state, &MidiRemoveListener);
    lua_setfield(state, -2, "removeListener");
    lua_setglobal(state, "midi");

    lua_newtable(state);
    lua_newtable(state);
    lua_pushinteger(state, 0); lua_setfield(state, -2, "always");
    lua_pushinteger(state, 1); lua_setfield(state, -2, "error");
    lua_pushinteger(state, 2); lua_setfield(state, -2, "warning");
    lua_pushinteger(state, 3); lua_setfield(state, -2, "info");
    lua_pushinteger(state, 4); lua_setfield(state, -2, "debug");
    lua_setfield(state, -2, "logtype");
    lua_pushcfunction(state, &LogMessage);
    lua_setfield(state, -2, "Message");
    lua_setglobal(state, "Log");
  }

  void Uninstall(lua_State* state) {
    lua_sethook(state, nullptr, 0, 0);
    if (note_on_ref_ != LUA_NOREF) luaL_unref(state, LUA_REGISTRYINDEX, note_on_ref_);
    if (note_off_ref_ != LUA_NOREF) luaL_unref(state, LUA_REGISTRYINDEX, note_off_ref_);
    note_on_ref_ = LUA_NOREF;
    note_off_ref_ = LUA_NOREF;
    lua_pushnil(state);
    lua_setfield(state, LUA_REGISTRYINDEX, registry_key);
    lua_pushnil(state);
    lua_setglobal(state, "params");
    lua_pushnil(state);
    lua_setglobal(state, "skinvars");
    lua_pushnil(state);
    lua_setglobal(state, "midi");
    lua_pushnil(state);
    lua_setglobal(state, "Log");
    state_ = nullptr;
  }

  bool EmitNoteOn(int note, int velocity, int channel) {
    return Emit(note_on_ref_, note, velocity, channel);
  }
  bool EmitNoteOff(int note, int channel) {
    return Emit(note_off_ref_, note, 0, channel);
  }

  bool ExerciseCallbackBudget() {
    if (!state_) return false;
    constexpr const char* script =
        "midi.onNoteOn(function() while true do end end)";
    if (luaL_dostring(state_, script) != LUA_OK) {
      lua_pop(state_, 1);
      return false;
    }
    const bool bounded = !EmitNoteOn(60, 100, 1);
    RemoveMidiListener(1);
    return bounded;
  }
  void RemoveMidiListener(int id) {
    if (!state_) return;
    if (id == 1 && note_on_ref_ != LUA_NOREF) {
      luaL_unref(state_, LUA_REGISTRYINDEX, note_on_ref_);
      note_on_ref_ = LUA_NOREF;
    } else if (id == 2 && note_off_ref_ != LUA_NOREF) {
      luaL_unref(state_, LUA_REGISTRYINDEX, note_off_ref_);
      note_off_ref_ = LUA_NOREF;
    }
  }

private:
  static constexpr const char* registry_key = "pulp.rml.fixture.lua_bridge";
  static LuaBridge* Current(lua_State* state) {
    lua_getfield(state, LUA_REGISTRYINDEX, registry_key);
    auto* bridge = static_cast<LuaBridge*>(lua_touserdata(state, -1));
    lua_pop(state, 1);
    return bridge;
  }

  static int LogMessage(lua_State* state) {
    const auto level = luaL_checkinteger(state, 1);
    size_t length = 0;
    const auto* message = luaL_checklstring(state, 2, &length);
    if (level < 0 || level > 4) return luaL_error(state, "invalid Log type");
    if (length > 4096) return luaL_error(state, "Log message exceeds 4096 bytes");
    static constexpr Rml::Log::Type types[] = {
        Rml::Log::LT_ALWAYS, Rml::Log::LT_ERROR, Rml::Log::LT_WARNING,
        Rml::Log::LT_INFO, Rml::Log::LT_DEBUG};
    Rml::Log::Message(types[level], "%.*s", static_cast<int>(length), message);
    return 0;
  }

  static int ParamsGet(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    if (!bridge) return luaL_error(state, "params unavailable");
    if (std::string_view(name) == "Cutoff") lua_pushnumber(state, bridge->model_.cutoff);
    else if (std::string_view(name) == "Sync") lua_pushinteger(state, bridge->model_.sync);
    else if (std::string_view(name) == "Waveform") lua_pushinteger(state, bridge->model_.waveform);
    else if (std::string_view(name) == "Lfo2Dest_value") lua_pushinteger(state, bridge->model_.lfo2_dest_value);
    else return luaL_error(state, "unknown parameter: %s", name);
    return 1;
  }

  static int ParamsSet(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    if (!bridge) return luaL_error(state, "params unavailable");
    if (std::string_view(name) == "Cutoff") bridge->model_.cutoff = static_cast<float>(luaL_checknumber(state, 2));
    else if (std::string_view(name) == "Sync") bridge->model_.sync = static_cast<int>(luaL_checkinteger(state, 2));
    else if (std::string_view(name) == "Waveform") bridge->model_.waveform = static_cast<int>(luaL_checkinteger(state, 2));
    else if (std::string_view(name) == "Lfo2Dest_value") {
      const auto value = static_cast<int>(luaL_checkinteger(state, 2));
      if (value < 0 || value > 8) return luaL_error(state, "Lfo2Dest_value out of range");
      bridge->model_.lfo2_dest_value = value;
      bridge->model_.lfo2_dest = value;
    } else return luaL_error(state, "unknown parameter: %s", name);
    bridge->handle_.DirtyAllVariables();
    return 0;
  }

  static int ParamsGetInfo(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    if (!bridge) return luaL_error(state, "params unavailable");
    const std::string_view parameter(name);
    if (parameter != "Cutoff" && parameter != "Sync" && parameter != "Waveform" &&
        parameter != "Lfo2Dest_value") return luaL_error(state, "unknown parameter: %s", name);
    lua_newtable(state);
    lua_pushstring(state, name); lua_setfield(state, -2, "name");
    lua_pushstring(state, name); lua_setfield(state, -2, "displayName");
    lua_pushinteger(state, 0); lua_setfield(state, -2, "min");
    lua_pushinteger(state, parameter == "Lfo2Dest_value" ? 8 : 1); lua_setfield(state, -2, "max");
    lua_pushnumber(state, parameter == "Cutoff" ? 0.25 : 0.0); lua_setfield(state, -2, "defaultValue");
    lua_pushboolean(state, parameter == "Sync"); lua_setfield(state, -2, "isBool");
    lua_pushboolean(state, 0); lua_setfield(state, -2, "isBipolar");
    return 1;
  }

  static int ParamsGetText(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    if (!bridge) return luaL_error(state, "params unavailable");
    if (std::string_view(name) == "Cutoff") {
      char text[32] = {};
      const int written = std::snprintf(text, sizeof(text), "%.2f",
                                        static_cast<double>(bridge->model_.cutoff));
      if (written < 0 || static_cast<std::size_t>(written) >= sizeof(text))
        return luaL_error(state, "parameter text formatting failed");
      lua_pushstring(state, text);
    }
    else if (std::string_view(name) == "Sync")
      lua_pushstring(state, bridge->model_.sync ? "On" : "Off");
    else if (std::string_view(name) == "Waveform")
      lua_pushfstring(state, "%d", bridge->model_.waveform);
    else if (std::string_view(name) == "Lfo2Dest_value")
      lua_pushfstring(state, "%d", bridge->model_.lfo2_dest_value);
    else return luaL_error(state, "unknown parameter: %s", name);
    return 1;
  }

  static int ParamsGetCurrentPart(lua_State* state) {
    if (!Current(state)) return luaL_error(state, "params unavailable");
    lua_pushinteger(state, 0);
    return 1;
  }

  static int SkinVarsGet(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    if (!bridge) return luaL_error(state, "skinvars unavailable");
    const auto* scope = lua_isnoneornil(state, 2) ? "instance" : luaL_checkstring(state, 2);
    if (std::string_view(scope) != "instance" && std::string_view(scope) != "global")
      return luaL_error(state, "unsupported skinvars scope: %s", scope);
    const std::string* found = nullptr;
    if (std::string_view(scope) == "global") {
      const auto it = global_skinvars_.find(name);
      if (it != global_skinvars_.end()) found = &it->second;
    } else {
      const auto it = bridge->skinvars_.find(name);
      if (it != bridge->skinvars_.end()) found = &it->second;
      if (!found) {
        const auto global = global_skinvars_.find(name);
        if (global != global_skinvars_.end()) found = &global->second;
      }
    }
    if (!found) return 0;
    lua_pushlstring(state, found->data(), found->size());
    return 1;
  }

  static int SkinVarsSet(lua_State* state) {
    auto* bridge = Current(state);
    const auto* name = luaL_checkstring(state, 1);
    const auto* value = luaL_checkstring(state, 2);
    if (!bridge) return luaL_error(state, "skinvars unavailable");
    const auto* scope = lua_isnoneornil(state, 3) ? "instance" : luaL_checkstring(state, 3);
    if (std::string_view(scope) != "instance" && std::string_view(scope) != "global")
      return luaL_error(state, "unsupported skinvars scope: %s", scope);
    auto& values = std::string_view(scope) == "global" ? global_skinvars_ : bridge->skinvars_;
    values[name] = value;
    return 0;
  }

  static int MidiOnNoteOn(lua_State* state) {
    auto* bridge = Current(state);
    luaL_checktype(state, 1, LUA_TFUNCTION);
    if (!bridge) return luaL_error(state, "midi unavailable");
    if (bridge->note_on_ref_ != LUA_NOREF) luaL_unref(state, LUA_REGISTRYINDEX, bridge->note_on_ref_);
    lua_pushvalue(state, 1);
    bridge->note_on_ref_ = luaL_ref(state, LUA_REGISTRYINDEX);
    lua_pushinteger(state, 1);
    return 1;
  }

  static int MidiOnNoteOff(lua_State* state) {
    auto* bridge = Current(state);
    luaL_checktype(state, 1, LUA_TFUNCTION);
    if (!bridge) return luaL_error(state, "midi unavailable");
    if (bridge->note_off_ref_ != LUA_NOREF) luaL_unref(state, LUA_REGISTRYINDEX, bridge->note_off_ref_);
    lua_pushvalue(state, 1);
    bridge->note_off_ref_ = luaL_ref(state, LUA_REGISTRYINDEX);
    lua_pushinteger(state, 2);
    return 1;
  }

  static int MidiRemoveListener(lua_State* state) {
    auto* bridge = Current(state);
    const auto id = static_cast<int>(luaL_checkinteger(state, 1));
    if (!bridge) return luaL_error(state, "midi unavailable");
    if (id == 1 && bridge->note_on_ref_ != LUA_NOREF) {
      luaL_unref(state, LUA_REGISTRYINDEX, bridge->note_on_ref_);
      bridge->note_on_ref_ = LUA_NOREF;
    } else if (id == 2 && bridge->note_off_ref_ != LUA_NOREF) {
      luaL_unref(state, LUA_REGISTRYINDEX, bridge->note_off_ref_);
      bridge->note_off_ref_ = LUA_NOREF;
    }
    return 0;
  }

  static void InstructionHook(lua_State* state, lua_Debug*) {
    luaL_error(state, "lua callback instruction budget exceeded");
  }

  bool Emit(int ref, int note, int velocity, int channel) {
    if (!state_ || ref == LUA_NOREF) return false;
    lua_rawgeti(state_, LUA_REGISTRYINDEX, ref);
    lua_pushinteger(state_, note);
    if (velocity != 0) lua_pushinteger(state_, velocity);
    lua_pushinteger(state_, channel);
    lua_sethook(state_, &InstructionHook, LUA_MASKCOUNT,
                kCallbackInstructionBudget);
    const int result = lua_pcall(state_, velocity != 0 ? 3 : 2, 0, 0);
    lua_sethook(state_, nullptr, 0, 0);
    if (result != LUA_OK) {
      lua_pop(state_, 1);
      return false;
    }
    return true;
  }

  FixtureModel& model_;
  Rml::DataModelHandle& handle_;
  std::unordered_map<std::string, std::string> skinvars_;
  static inline std::unordered_map<std::string, std::string> global_skinvars_;
  lua_State* state_ = nullptr;
  int note_on_ref_ = LUA_NOREF;
  int note_off_ref_ = LUA_NOREF;
};

class RuntimeInstance final {
public:
  RuntimeInstance(std::string name, std::filesystem::path fixture_root,
                  std::string document_name = "skin.rml",
                  std::vector<std::filesystem::path> shared_roots = {})
      : name_(std::move(name)), document_name_(std::move(document_name)),
        system_(core_), renderer_(core_),
        compat_instancer_({}, {}, {}, [](std::string_view group, std::string_view page) {
          return group == "pages" && (page == "main" || page == "browser" ||
                                       page == "performance");
        }) {
    shared_roots.insert(shared_roots.begin(), std::move(fixture_root));
    files_ = std::make_unique<FileProvider>(core_, std::move(shared_roots));
  }
  ~RuntimeInstance() { Shutdown(); }

  bool Initialise() {
    pulp::rml::SetFileInterface(core_, files_.get());
    pulp::rml::SetSystemInterface(core_, &system_);
    pulp::rml::SetRenderInterface(core_, &renderer_);
    renderer_.set_texture_loader([this](std::string_view source) {
      const auto encoded = files_->ReadAll(source);
      if (!encoded) return std::optional<pulp::rml::TextureImage>{};
      png_image image{};
      image.version = PNG_IMAGE_VERSION;
      if (!png_image_begin_read_from_memory(&image, encoded->data(), encoded->size()))
        return std::optional<pulp::rml::TextureImage>{};
      image.format = PNG_FORMAT_RGBA;
      std::vector<Rml::byte> rgba(PNG_IMAGE_SIZE(image));
      if (!png_image_finish_read(&image, nullptr, rgba.data(), 0, nullptr)) {
        png_image_free(&image);
        return std::optional<pulp::rml::TextureImage>{};
      }
      const Rml::Vector2i dimensions{static_cast<int>(image.width), static_cast<int>(image.height)};
      png_image_free(&image);
      return std::optional<pulp::rml::TextureImage>{pulp::rml::TextureImage{dimensions, std::move(rgba)}};
    });
    if (!pulp::rml::Initialise(core_)) return false;
    // These declarations are the public RmlUi skin contract used by the
    // Usual Suspects controls. Registration only makes the source parseable;
    // the corresponding custom elements still own their behavior.
    auto& properties = pulp::rml::RegisterProperty("isToggle", "1", false);
    properties.AddParser("number");
    pulp::rml::RegisterProperty("valueOn", "1", false).AddParser("number");
    pulp::rml::RegisterProperty("valueOff", "-1", false).AddParser("number");
    pulp::rml::RegisterProperty("frames", "128", false).AddParser("number");
    pulp::rml::RegisterProperty("speed", "0.01", false).AddParser("number");
    pulp::rml::RegisterProperty("spriteprefix", "frame", false).AddParser("string");
    pulp::rml::RegisterProperty("speedScaleShift", "0.1", false).AddParser("number");
    pulp::rml::RegisterProperty("speedScaleCtrl", "0.2", false).AddParser("number");
    pulp::rml::RegisterProperty("speedScaleAlt", "0.5", false).AddParser("number");
    pulp::rml::RegisterProperty("items-per-column", "16", false).AddParser("number");
    pulp::rml::RegisterProperty("indent-margin-left", "0", false).AddParser("length");
    pulp::rml::RegisterProperty("indent-padding-left", "0", false).AddParser("length");
    pulp::rml::RegisterProperty("stroke-width", "2dp", false).AddParser("length");
    pulp::rml::RegisterProperty("stroke-outline-width", "0dp", false).AddParser("length");
    pulp::rml::RegisterProperty("stroke-outline-color", "#000000", false).AddParser("color");
    auto* fonts = pulp::rml::GetFontEngineInterface(core_);
    const auto load_font = [&](const char* path, bool fallback, Rml::Style::FontWeight weight) {
      return files_->CanOpen(path) && fonts && pulp::rml::LoadFontFace(core_, path, fallback, weight);
    };
    const bool fonts_ok =
        load_font("DSEG14Classic-BoldItalic.ttf", false, Rml::Style::FontWeight::Bold) &&
        load_font("DSEG7Classic-BoldItalic.ttf", false, Rml::Style::FontWeight::Bold) &&
        load_font("Roboto-VariableFont_wdth_wght.ttf", true, Rml::Style::FontWeight::Normal) &&
        load_font("Roboto-Italic-VariableFont_wdth_wght.ttf", true, Rml::Style::FontWeight::Normal);
    if (std::getenv("PULP_RML_ENTRY") && !fonts_ok) {
      std::fputs("RML_FONT_REGISTRATION_FAILED\n", stderr);
      return false;
    }
    for (const auto* tag : {"button", "canvas", "combo", "knob", "list", "listentry",
                            "splitter", "strokes", "tree", "treenode", "buttonhittest",
                            "combotext"})
      pulp::rml::RegisterElementInstancer(tag, &compat_instancer_);
    pulp::rml::InitialiseLua(core_);
    initialised_ = true;
    return true;
  }

  bool Open(std::string context_name) {
    context_name_ = std::move(context_name);
    const bool external_probe = std::getenv("PULP_RML_ENTRY") != nullptr;
    context_ = pulp::rml::CreateContext(core_, context_name_, {320, 180});
    if (!context_) return false;
    // External documents must never see the synthetic fixture provider. A
    // changed skin could otherwise resolve qualified expressions against
    // fixture values and turn an unconnected probe into false product proof.
    // The real product adapter must publish these models before LoadDocument.
    if (!external_probe) {
      auto model = context_->CreateDataModel("partCurrent");
      if (!model) return false;
      auto fields = model.RegisterStruct<FixtureModel>();
      if (!fields || !fields.RegisterMember("Cutoff", &FixtureModel::cutoff) ||
          !fields.RegisterMember("Sync", &FixtureModel::sync) ||
          !fields.RegisterMember("Waveform", &FixtureModel::waveform) ||
          !fields.RegisterMember("Lfo2Dest", &FixtureModel::lfo2_dest) ||
          !fields.RegisterMember("Lfo2Dest_value", &FixtureModel::lfo2_dest_value) ||
          !model.Bind("partCurrent", &fixture_model_)) return false;
      if (!model.BindFunc("Cutoff", [this](Rml::Variant& destination) {
          destination = fixture_model_.cutoff;
        }, [this](const Rml::Variant& source) {
          fixture_model_.cutoff = pulp::rml::VariantGet<float>(source, core_);
        }) || !model.BindFunc("Sync", [this](Rml::Variant& destination) {
          destination = fixture_model_.sync;
        }, [this](const Rml::Variant& source) {
          fixture_model_.sync = pulp::rml::VariantGet<int>(source, core_);
        }) || !model.BindFunc("Waveform", [this](Rml::Variant& destination) {
          destination = fixture_model_.waveform;
        }, [this](const Rml::Variant& source) {
          fixture_model_.waveform = pulp::rml::VariantGet<int>(source, core_);
        }) || !model.BindFunc("Lfo2Dest_value", [this](Rml::Variant& destination) {
          destination = fixture_model_.lfo2_dest_value;
        }, [this](const Rml::Variant& source) {
          fixture_model_.lfo2_dest_value = pulp::rml::VariantGet<int>(source, core_);
          fixture_model_.lfo2_dest = fixture_model_.lfo2_dest_value;
        })) return false;
      fixture_model_handle_ = model.GetModelHandle();
      auto patch_model = context_->CreateDataModel("patchmanager");
      if (!patch_model) return false;
      auto patch_fields = patch_model.RegisterStruct<PatchManagerModel>();
      if (!patch_fields || !patch_fields.RegisterMember("SelectedRow", &PatchManagerModel::selected_row) ||
          !patch_fields.RegisterMember("SelectedName", &PatchManagerModel::selected_name) ||
          !patch_fields.RegisterMember("patchName", &PatchManagerModel::patch_name) ||
          !patch_fields.RegisterMember("patchDatasource", &PatchManagerModel::patch_datasource) ||
          !patch_fields.RegisterMember("patchCategories", &PatchManagerModel::patch_categories) ||
          !patch_fields.RegisterMember("patchTags", &PatchManagerModel::patch_tags) ||
          !patch_fields.RegisterMember("status", &PatchManagerModel::status) ||
          !patch_model.Bind("patchmanager", &patch_model_)) return false;
      if (!patch_model.Bind("patchName", &patch_model_.patch_name) ||
         !patch_model.Bind("patchDatasource", &patch_model_.patch_datasource) ||
         !patch_model.Bind("patchCategories", &patch_model_.patch_categories) ||
         !patch_model.Bind("patchTags", &patch_model_.patch_tags) ||
         !patch_model.Bind("status", &patch_model_.status)) return false;
      patch_model_handle_ = patch_model.GetModelHandle();
      lua_bridge_ = std::make_unique<LuaBridge>(fixture_model_, fixture_model_handle_);
      lua_bridge_->Install(core_.lua_state);
    } else {
      // External packages receive only the model namespaces they author
      // against.  Do not install fixture values or setters here: the real
      // product host must replace these empty constructors with an
      // authoritative publisher before claiming model or action parity.
      auto part_model = context_->CreateDataModel("partCurrent");
      auto patch_model = context_->CreateDataModel("patchmanager");
      if (!part_model || !patch_model) return false;
      fixture_model_handle_ = part_model.GetModelHandle();
      patch_model_handle_ = patch_model.GetModelHandle();
    }
    document_ = context_->LoadDocument(document_name_);
    if (!document_) return false;
    document_->SetAttribute("data-instance", name_);
    document_->Show();
    renderer_.begin_frame();
    const bool rendered = context_->Update() && context_->Render();
    return rendered && !HasBlockingDiagnostics();
  }

  bool Check(std::string_view expected_count) const {
    if (!document_) return false;
    return document_->GetAttribute<Rml::String>("data-pulp", "") == "loaded" &&
           document_->GetAttribute<Rml::String>("data-instance", "") == name_ &&
           document_->GetAttribute<Rml::String>("data-lua-sandbox", "") == "safe" &&
           document_->GetAttribute<Rml::String>("data-lua-skinvar", "") == "teal" &&
           document_->GetAttribute<Rml::String>("data-lua-global-skinvar", "") == "dark" &&
           document_->GetAttribute<Rml::String>("data-lua-log", "") == "sent" &&
           document_->GetAttribute<Rml::String>("data-lua-rmlui", "") == "userdata" &&
           document_->GetAttribute<Rml::String>("data-lua-rmlui-key", "") == "number" &&
           document_->GetAttribute<Rml::String>("data-count", "") == expected_count;
  }

  bool CheckLuaParam(std::string_view expected) const {
    return document_ && document_->GetAttribute<Rml::String>("data-lua-params", "") == expected;
  }

  bool CheckLuaMetadata() const {
    return document_ && document_->GetAttribute<Rml::String>("data-lua-param-range", "") == "0:1" &&
           document_->GetAttribute<Rml::String>("data-lua-current-part", "") == "0" &&
           document_->GetAttribute<Rml::String>("data-lua-param-text", "") == "0.25";
  }

  bool ExerciseMidiCallbacks() {
    if (!lua_bridge_ || !document_ || !lua_bridge_->EmitNoteOn(60, 100, 2) ||
        !lua_bridge_->EmitNoteOff(60, 2)) return false;
    const bool delivered = document_->GetAttribute<Rml::String>("data-midi-note", "") == "60:100:2" &&
                           document_->GetAttribute<Rml::String>("data-midi-off", "") == "60:2";
    lua_bridge_->RemoveMidiListener(1);
    lua_bridge_->RemoveMidiListener(2);
    return delivered && !lua_bridge_->EmitNoteOn(60, 100, 2) && !lua_bridge_->EmitNoteOff(60, 2);
  }

  bool ExerciseLuaCallbackBudget() {
    return lua_bridge_ && lua_bridge_->ExerciseCallbackBudget();
  }

  bool SetMutation(std::string value) {
    if (!document_) return false;
    document_->SetAttribute("data-mutated", value);
    return document_->GetAttribute<Rml::String>("data-mutated", "") == value;
  }

  bool ExerciseDataModelReadback() {
    if (!document_) return false;
    fixture_model_.cutoff = 0.75F;
    fixture_model_.sync = 1;
    fixture_model_.waveform = 3;
    fixture_model_handle_.DirtyAllVariables();
    const bool ticked = Tick();
    const auto value = document_->GetElementById("panel")->GetAttribute<Rml::String>("title", "");
    std::fprintf(stderr, "RML_MODEL_READBACK value=%s ticked=%d\n", value.c_str(), ticked ? 1 : 0);
    return ticked && value.rfind("0.75", 0) == 0;
  }

  bool ExerciseProductModelContract() {
    if (!document_) return false;
    // Nodal's second LFO destination is a nine-value choice (0..8), and the
    // browser model must publish a selected row/name pair as one update.
    fixture_model_.lfo2_dest = 8;
    fixture_model_.lfo2_dest_value = 8;
    patch_model_.selected_row = 17;
    patch_model_.selected_name = "Factory 017";
    patch_model_.patch_name = "Factory 017";
    patch_model_.patch_datasource = "factory";
    patch_model_.patch_categories = "Factory";
    patch_model_.patch_tags = "classic,test";
    patch_model_.status = "selected";
    fixture_model_handle_.DirtyAllVariables();
    patch_model_handle_.DirtyAllVariables();
    if (!Tick()) return false;
    const auto* panel = document_->GetElementById("panel");
    const auto* patch = document_->GetElementById("patch-contract");
    const bool valid = fixture_model_.lfo2_dest == 8 && fixture_model_.lfo2_dest_value == 8 &&
                       patch_model_.selected_row == 17 && patch_model_.selected_name == "Factory 017" &&
                       panel && panel->GetAttribute<Rml::String>("lfo2", "") == "8" && patch &&
                       patch->GetAttribute<Rml::String>("patch-name", "") == "Factory 017" &&
                       patch->GetAttribute<Rml::String>("patch-source", "") == "factory" &&
                       patch->GetAttribute<Rml::String>("patch-categories", "") == "Factory" &&
                       patch->GetAttribute<Rml::String>("patch-tags", "") == "classic,test" &&
                       patch->GetAttribute<Rml::String>("patch-status", "") == "selected";
    std::fprintf(stderr, "RML_PRODUCT_MODEL_READBACK lfo2_dest=%d patch_row=%d valid=%d\n",
                 fixture_model_.lfo2_dest, patch_model_.selected_row, valid ? 1 : 0);
    return valid;
  }

  bool ExerciseAuthoredControls() {
    if (!document_) return false;
    auto* knob = document_->GetElementById("cutoff");
    auto* button = document_->GetElementById("sync");
    auto* combo = document_->GetElementById("wave");
    auto* list = document_->GetElementById("list");
    auto* list_entry = document_->GetElementById("list-entry");
    auto* direct_write = document_->GetElementById("direct-write");
    auto* tab = document_->GetElementById("main-tab");
    auto* lua_button = document_->GetElementById("lua-button");
    const bool all_instancers = document_->GetElementById("canvas") &&
                                document_->GetElementById("list") &&
                                document_->GetElementById("list-entry") &&
                                document_->GetElementById("splitter") &&
                                document_->GetElementById("strokes") &&
                                document_->GetElementById("tree") &&
                                document_->GetElementById("tree-node") &&
                                document_->GetElementById("sync-hit") &&
                                document_->GetElementById("wave-text");
    if (!knob || !button || !combo || !list || !list_entry || !tab || !lua_button || !direct_write || !all_instancers) return false;
    const bool knob_dispatched = knob->DispatchEvent("click", {});
    const bool button_dispatched = button->DispatchEvent("click", {});
    const bool combo_dispatched = combo->DispatchEvent("click", {});
    const bool list_dispatched = list->DispatchEvent("click", {});
    const bool list_entry_dispatched = list_entry->DispatchEvent("click", {});
    const bool tab_dispatched = tab->DispatchEvent("click", {});
    const bool lua_dispatched = lua_button->DispatchEvent("click", {});
    // A declarative data-event-click is handled by CompatElement and then
    // stopped before RmlUi's DataControllerEvent can invoke the setter a
    // second time. Its DispatchEvent result is therefore false by design;
    // validate the authoritative readback below instead of propagation.
    direct_write->DispatchEvent("click", {});
    return knob_dispatched && button_dispatched && combo_dispatched && list_dispatched &&
           list_entry_dispatched && tab_dispatched &&
           lua_dispatched &&
           knob->GetAttribute<Rml::String>("data-last-event", "") == "click" &&
           button->GetAttribute<Rml::String>("data-last-event", "") == "click" &&
           combo->GetAttribute<Rml::String>("data-last-event", "") == "click" &&
           combo->GetAttribute<Rml::String>("data-open", "") == "1" &&
           list->GetAttribute<Rml::String>("data-last-event", "") == "click" &&
           list_entry->GetAttribute<Rml::String>("data-last-event", "") == "click" &&
           tab->GetAttribute<Rml::String>("data-tab-selected", "") == "main" &&
           document_->GetAttribute<Rml::String>("data-lua-click", "") == "handled" &&
           button->GetAttribute<Rml::String>("value", "") == "1" &&
           button->IsPseudoClassSet("checked") &&
           fixture_model_.sync == 1 &&
           fixture_model_.cutoff == 0.5F && fixture_model_.lfo2_dest_value == 4;
  }

  bool HasMutation(std::string_view value) const {
    return document_ && document_->GetAttribute<Rml::String>("data-mutated", "") == value;
  }

  bool Tick() {
    if (!context_) return false;
    renderer_.begin_frame();
    const bool rendered = context_->Update() && context_->Render();
    return rendered && !HasBlockingDiagnostics();
  }

  bool Reopen() {
    if (!context_) return false;
    pulp::rml::RemoveContext(core_, context_name_);
    context_ = nullptr;
    document_ = nullptr;
    return Open(context_name_);
  }

  int compiled() const { return static_cast<int>(renderer_.receipt().compiled_geometry); }
  int rendered() const { return static_cast<int>(renderer_.receipt().draw_calls); }
  bool HasBlockingDiagnostics() const { return system_.HasBlockingDiagnostics(); }
  const std::vector<std::string>& diagnostics() const { return system_.diagnostics(); }

  void Shutdown() {
    if (lua_bridge_ && core_.lua_state)
      lua_bridge_->Uninstall(core_.lua_state);
    lua_bridge_.reset();
    if (context_) {
      pulp::rml::RemoveContext(core_, context_name_);
      context_ = nullptr;
      document_ = nullptr;
    }
    if (initialised_) {
      pulp::rml::Shutdown(core_);
      initialised_ = false;
    }
  }

private:
  std::string name_;
  std::string context_name_;
  std::string document_name_;
  pulp::rml::CoreInstance core_;
  std::unique_ptr<FileProvider> files_;
  System system_;
  pulp::rml::FrameRecorder renderer_;
  pulp::rml::CompatInstancer compat_instancer_;
  FixtureModel fixture_model_;
  PatchManagerModel patch_model_;
  std::unique_ptr<LuaBridge> lua_bridge_;
  Rml::DataModelHandle fixture_model_handle_;
  Rml::DataModelHandle patch_model_handle_;
  Rml::Context* context_ = nullptr;
  Rml::ElementDocument* document_ = nullptr;
  bool initialised_ = false;
};

bool SharedCoreContextCheck() {
  pulp::rml::CoreInstance core;
  FileProvider files(core, PULP_RML_FIXTURE_DIR);
  System system(core);
  pulp::rml::FrameRecorder renderer(core);
  pulp::rml::CompatInstancer compat_instancer;
  pulp::rml::SetFileInterface(core, &files);
  pulp::rml::SetSystemInterface(core, &system);
  pulp::rml::SetRenderInterface(core, &renderer);
  if (!pulp::rml::Initialise(core)) return false;
  for (const auto* tag : {"button", "canvas", "combo", "knob", "list", "listentry",
                          "splitter", "strokes", "tree", "treenode", "buttonhittest",
                          "combotext"})
    pulp::rml::RegisterElementInstancer(tag, &compat_instancer);
  pulp::rml::InitialiseLua(core);
  auto* left = pulp::rml::CreateContext(core, "shared-left", {320, 180});
  auto* right = pulp::rml::CreateContext(core, "shared-right", {320, 180});
  auto* left_doc = left ? left->LoadDocument("skin.rml") : nullptr;
  auto* right_doc = right ? right->LoadDocument("skin.rml") : nullptr;
  if (!left_doc || !right_doc) return false;
  left_doc->Show(); right_doc->Show();
  renderer.begin_frame();
  const bool rendered = left->Update() && left->Render() && right->Update() && right->Render();
  const bool shared_state = left_doc->GetAttribute<Rml::String>("data-count", "") == "1" &&
                            right_doc->GetAttribute<Rml::String>("data-count", "") == "2";
  pulp::rml::RemoveContext(core, "shared-left");
  pulp::rml::RemoveContext(core, "shared-right");
  pulp::rml::Shutdown(core);
  return rendered && shared_state;
}
} // namespace

int main() {
  std::setbuf(stdout, nullptr);
  const auto temp_root = std::filesystem::temp_directory_path();
  auto guard_sandbox = temp_root / ("pulp-rml-provider-guards-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  while (!std::filesystem::create_directory(guard_sandbox, ec) &&
         ec == std::errc::file_exists)
    guard_sandbox += "-next";
  const auto guard_root = guard_sandbox / "root";
  const auto guard_shared = guard_sandbox / "shared";
  const auto outside = guard_sandbox / "outside.txt";
  std::filesystem::create_directories(guard_root, ec);
  std::filesystem::create_directories(guard_shared, ec);
  { std::ofstream(guard_root / "safe.txt") << "safe"; std::ofstream(outside) << "outside"; }
  std::filesystem::create_symlink(outside, guard_root / "escape.txt", ec);
  pulp::rml::CoreInstance guard_core;
  FileProvider guard_files(guard_core, guard_root);
  const bool guard_passed = !ec && guard_files.CanOpen("safe.txt") &&
      guard_files.CanOpen("nested/../safe.txt") && !guard_files.CanOpen("/etc/passwd") &&
      !guard_files.CanOpen("../outside.txt") &&
      !guard_files.CanOpen("escape.txt");
  std::ofstream(guard_shared / "shared.rml") << "shared";
  std::ofstream(guard_shared / "pm-add-folder.png") << "folder icon";
  pulp::rml::CoreInstance multi_root_core;
  FileProvider multi_root_files(multi_root_core,
                                std::vector<std::filesystem::path>{guard_root, guard_shared});
  const bool multi_root_passed = multi_root_files.CanOpen("shared.rml");
  std::ofstream(guard_root / "shared.rml") << "ambiguous";
  const bool ambiguity_rejected = !multi_root_files.CanOpen("shared.rml");
  FileProvider precedence_files(multi_root_core,
                                std::vector<std::filesystem::path>{guard_root, guard_shared}, true);
  const bool precedence_selected = precedence_files.CanOpen("shared.rml");
  const bool compatibility_alias = multi_root_files.CanOpen("folder-open.png");
  std::filesystem::remove(guard_root / "escape.txt", ec);
  std::filesystem::remove(guard_root / "safe.txt", ec);
  std::filesystem::remove(guard_root, ec);
  std::filesystem::remove(guard_shared, ec);
  std::filesystem::remove(outside, ec);
  std::filesystem::remove(guard_sandbox, ec);
  if (!guard_passed || !multi_root_passed || !ambiguity_rejected || !precedence_selected ||
      !compatibility_alias) {
    std::fputs("RML_FILE_PROVIDER_GUARDS_FAILED\n", stderr); return 1;
  }
  if (!SharedCoreContextCheck()) {
    std::fputs("RML_SHARED_CORE_CONTEXT_FAILED\n", stderr); return 9;
  }
  if (const char* external_entry = std::getenv("PULP_RML_ENTRY")) {
    const std::filesystem::path entry(external_entry);
    const auto root = entry.parent_path();
    std::vector<std::filesystem::path> shared;
    if (const char* shared_root = std::getenv("PULP_RML_SHARED_ROOT"))
      shared.emplace_back(shared_root);
    RuntimeInstance external("external", root, entry.filename().string(), std::move(shared));
    if (!external.Initialise()) {
      std::fputs("RML_EXTERNAL_INITIALISE_FAILED\n", stderr); return 11;
    }
    if (!external.Open("pulp-rml-external")) {
      if (external.HasBlockingDiagnostics()) {
        std::fputs("RML_EXTERNAL_ASSET_OR_FONT_DIAGNOSTICS\n", stderr);
        for (const auto& diagnostic : external.diagnostics())
          std::fprintf(stderr, "RML_DIAGNOSTIC %s\n", diagnostic.c_str());
        return 13;
      }
      std::fputs("RML_EXTERNAL_PARSE_OR_RENDER_FAILED\n", stderr); return 12;
    }
    std::printf("RML_EXTERNAL_PASS compiled_geometry=%d rendered=%d\n",
                external.compiled(), external.rendered());
    external.Shutdown();
    return 0;
  }
#if defined(PULP_RML_RUNTIME_GLOBAL_API)
  // The admitted Pulp SDK exposes RmlUi's process-wide core API.  Prove the
  // supported multi-context shape directly; constructing two independent
  // CoreInstance owners would overwrite the process-global interfaces and
  // double-shutdown the library.
  if (!SharedCoreContextCheck()) {
    std::fputs("RML_GLOBAL_CONTEXT_ISOLATION_FAILED\n", stderr);
    return 19;
  }
  std::puts("RML_RUNTIME_GLOBAL_CONTEXT_PASS");
  return 0;
#else
  RuntimeInstance left("left", PULP_RML_FIXTURE_DIR);
  RuntimeInstance right("right", PULP_RML_FIXTURE_DIR);
  if (!left.Initialise() || !right.Initialise()) {
    std::fputs("RML_INITIALISE_FAILED\n", stderr); return 2;
  }
  if (!left.Open("pulp-left") || !right.Open("pulp-right")) {
    for (const auto& diagnostic : left.diagnostics())
      std::fprintf(stderr, "RML_DIAGNOSTIC %s\n", diagnostic.c_str());
    for (const auto& diagnostic : right.diagnostics())
      std::fprintf(stderr, "RML_DIAGNOSTIC %s\n", diagnostic.c_str());
    std::fputs("RML_CONTEXT_OR_DOCUMENT_FAILED\n", stderr); return 3;
  }
  if (!left.Check("1") || !right.Check("1") || !left.CheckLuaParam("0.25") ||
      !right.CheckLuaParam("0.25") || !left.CheckLuaMetadata() || !right.CheckLuaMetadata()) {
    std::fputs("RML_LUA_INSTANCE_ISOLATION_FAILED\n", stderr); return 4;
  }
  if (!left.ExerciseAuthoredControls() || !right.ExerciseAuthoredControls()) {
    std::fputs("RML_CUSTOM_CONTROL_EVENT_FAILED\n", stderr); return 10;
  }
  if (!left.CheckLuaParam("0.5") || !right.CheckLuaParam("0.5")) {
    std::fputs("RML_LUA_PARAMS_WRITE_FAILED\n", stderr); return 16;
  }
  if (!left.ExerciseMidiCallbacks() || !right.ExerciseMidiCallbacks()) {
    std::fputs("RML_LUA_MIDI_CALLBACK_FAILED\n", stderr); return 17;
  }
  if (!left.ExerciseLuaCallbackBudget() || !right.ExerciseLuaCallbackBudget()) {
    std::fputs("RML_LUA_CALLBACK_BUDGET_FAILED\n", stderr); return 18;
  }
  if (!left.ExerciseDataModelReadback() || !right.ExerciseDataModelReadback()) {
    std::fputs("RML_DATA_MODEL_READBACK_FAILED\n", stderr); return 14;
  }
  if (!left.ExerciseProductModelContract() || !right.ExerciseProductModelContract()) {
    std::fputs("RML_PRODUCT_MODEL_CONTRACT_FAILED\n", stderr); return 15;
  }
  if (!left.SetMutation("only-left") || !right.SetMutation("only-right") ||
      !left.HasMutation("only-left") || !right.HasMutation("only-right")) {
    std::fputs("RML_DOM_MUTATION_FAILED\n", stderr); return 5;
  }
  if (!left.Reopen() || !right.Reopen() || !left.Check("2") || !right.Check("2") ||
      !left.CheckLuaParam("0.75") || !right.CheckLuaParam("0.75") ||
      left.HasMutation("only-left") || right.HasMutation("only-right")) {
    std::fputs("RML_CONTEXT_REOPEN_ISOLATION_FAILED\n", stderr); return 6;
  }
  left.Shutdown();
  if (!right.Tick() || !right.Check("2") || !right.Reopen() || !right.Check("3")) {
    std::fputs("RML_PEER_SURVIVAL_FAILED\n", stderr); return 7;
  }
  if (left.compiled() <= 0 || left.rendered() <= 0 || right.compiled() <= 0 || right.rendered() <= 0) {
    std::fputs("RML_RENDER_CAPTURE_EMPTY\n", stderr); return 8;
  }
  std::puts("RML_RUNTIME_MULTI_INSTANCE_PASS");
  left.Shutdown();
  right.Shutdown();
#endif
}
