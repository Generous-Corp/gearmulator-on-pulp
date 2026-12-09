#include "nodal_rml_lua_bridge.hpp"
#include "nodal_rml_lua_skinvars_test.hpp"
#include "nodal_skin_persistence_test.hpp"
#include "nodal_rml_midi_queue.hpp"

#include "nodal_test_require.hpp"
#include <cstdio>

namespace {
int run_lua(lua_State *state, const char *script) {
  const int result = luaL_dostring(state, script);
  if (result != LUA_OK)
    std::fprintf(stderr, "Lua test error: %s\n", lua_tostring(state, -1));
  return result;
}

class FakeAccess : public pulp_importer_native_nodal::NodalRmlHostAccess {
public:
  std::optional<pulp_importer_native_nodal::NodalProductModelSnapshot>
  rml_snapshot() const override {
    if (snapshots_until_missing == 0)
      return std::nullopt;
    if (snapshots_until_missing > 0)
      --snapshots_until_missing;
    pulp_importer_native_nodal::NodalProductModelSnapshot value;
    value.part = part;
    value.lfo2_dest_value = written;
    return value;
  }
  pulp_importer_native_nodal::NodalStoreSelectionState::Snapshot
  rml_selection() const override {
    return {};
  }
  bool rml_write_lfo2_dest(int value) override {
    if (value < 0 || value > 8)
      return false;
    written = value;
    return true;
  }
  std::optional<int> rml_read_parameter(std::string_view name) const override {
    if (name == "Lfo2Dest")
      return written;
    if (name == "O2Pitch")
      return vm_map ? sensitivity : pitch;
    if (name == "O2PitchSens")
      return sensitivity;
    if (name == "Cutoff")
      return cutoff;
    return {};
  }
  bool rml_write_parameter(std::string_view name, int value) override {
    if (name == "Lfo2Dest")
      return rml_write_lfo2_dest(value);
    if (name == "O2Pitch") {
      (vm_map ? sensitivity : pitch) = value;
      return true;
    }
    if (name == "O2PitchSens") {
      sensitivity = value;
      return true;
    }
    if (name == "Cutoff") {
      cutoff = value;
      return true;
    }
    return false;
  }
  std::optional<int>
  rml_lua_read_parameter(std::string_view name) const override {
    return name == "O2Pitch" ? std::optional<int>(pitch)
                             : rml_read_parameter(name);
  }
  bool rml_lua_write_parameter(std::string_view name, int value) override {
    if (name == "O2Pitch") {
      pitch = value;
      return true;
    }
    return rml_write_parameter(name, value);
  }
  mutable int snapshots_until_missing = -1;
  bool vm_map = true;
  int pitch = 60, sensitivity = 0, cutoff = 64;
  bool rml_select_row(uint32_t, bool) override { return false; }
  bool rml_step_preset(bool) override { return false; }
  std::optional<pulp_importer_native_nodal::NodalRmlMidiNote>
  rml_poll_midi_note() override {
    auto result = pending;
    pending.reset();
    return result;
  }
  void rml_deselect() override {}
  void rml_log(pulp_importer_native_nodal::NodalRmlLogType type,
               std::string_view message) override {
    log_type = type;
    log_message.assign(message);
    ++log_count;
  }
  int written = 3;
  int part = 2;
  std::optional<pulp_importer_native_nodal::NodalRmlMidiNote> pending;
  pulp_importer_native_nodal::NodalRmlLogType log_type =
      pulp_importer_native_nodal::NodalRmlLogType::Always;
  std::string log_message;
  int log_count = 0;
};

class DivergentAccess final : public FakeAccess {
public:
  bool rml_write_lfo2_dest(int value) override {
    (void)value;
    return true;
  }
};
} // namespace

int main() {
  test_nodal_skinvars();
  test_nodal_skin_persistence();
  pulp_importer_native_nodal::NodalRmlMidiNoteQueue<4> queue;
  for (uint8_t note = 0; note != 4; ++note)
    NODAL_REQUIRE(queue.push({true, note, 100, 1}));
  NODAL_REQUIRE(!queue.push({true, 4, 100, 1}));
  NODAL_REQUIRE(queue.dropped_count() == 1);
  for (uint8_t note = 0; note != 4; ++note) {
    const auto event = queue.pop();
    NODAL_REQUIRE(event && event->note == note);
  }
  NODAL_REQUIRE(!queue.pop());
  NODAL_REQUIRE(queue.push({true, 9, 100, 1}));
  queue.reset();
  NODAL_REQUIRE(!queue.pop());
  NODAL_REQUIRE(queue.dropped_count() == 0);
  FakeAccess access;
  lua_State *state = luaL_newstate();
  NODAL_REQUIRE(state);
  luaL_openlibs(state);
  pulp_importer_native_nodal::NodalRmlLuaBridge bridge(access);
  bridge.install(state);
  // The model may disappear after validation but before listener creation.
  access.snapshots_until_missing = 1;
  NODAL_REQUIRE(
      run_lua(state,
              "local ok,err=pcall(params.onChange,'Lfo2Dest',function() end); "
              "assert(not ok and string.find(err,'became unavailable'))") ==
      LUA_OK);
  access.snapshots_until_missing = -1;
  NODAL_REQUIRE(
      run_lua(state,
              "assert(params.get('Lfo2Dest_value') == 3);\n"
              "assert(params.get('Lfo2Dest') == 3);\n"
              "assert(params.getCurrentPart() == 2);\n"
              "assert(params.getText('Lfo2Dest') == '3');\n"
              "local info = params.getInfo('Lfo2Dest', 'current');\n"
              "assert(info.min == 0 and info.max == 8 and info.name == "
              "'Lfo2Dest');\n"
              "assert(params.getText('Lfo2Dest', 2) == '3');\n"
              "changes = 0;\n"
              "listener = params.onChange('Lfo2Dest', function(v, text) "
              "changes = changes + 1; assert(v == 7 and text == '7'); end);\n"
              "assert(select('#', params.set('Lfo2Dest', 7)) == 0);\n"
              "assert(changes == 0);\n"
              "assert(select('#', params.set('Lfo2Dest', 7)) == 0); "
              "assert(changes == 0);\n"
              "survivor = 0; survivor_id = params.onChange('Lfo2Dest', "
              "function() survivor = survivor + 1 end);\n"
              "collision_part_id = params.onPartChanged(function() end);\n"
              "assert(select('#', params.removeListener(collision_part_id)) == "
              "0);\n"
              "part_events = 0; part_seen = -1;\n"
              "part_id = params.onPartChanged(function(newPart) "
              "part_events = part_events + 1; part_seen = newPart end);\n"
              "current_events = 0;\n"
              "current_id = params.onChange('Lfo2Dest', function(v) "
              "current_events = current_events + 1 end);\n"
              "assert(select('#',skinvars.set('count', 7))==0);\n"
              "assert(skinvars.get('count') == 7);\n"
              "assert(select('#',skinvars.set('enabled', true))==0);\n"
              "assert(skinvars.get('enabled') == 1);\n"
              "assert(select('#',skinvars.set('ratio', 0.5))==0);\n"
              "assert(skinvars.get('ratio') == 1);\n"
              "assert(select('#',skinvars.set('label', 'teal'))==0);\n"
              "assert(skinvars.get('label') == 'teal');\n"
              "assert(skinvars.remove('count'));\n"
              "assert(skinvars.get('count') == nil);\n"
              "assert(Log.logtype.always == 0 and Log.logtype.error == 1 and "
              "Log.logtype.warning == 2 and Log.logtype.info == 3 and "
              "Log.logtype.debug == 4);\n"
              "Log.Message(Log.logtype.info, 'hello from skin')") == LUA_OK);
  bridge.dispatch_frame();
  NODAL_REQUIRE(run_lua(state, "assert(changes==1);assert(select('#',params."
                        "removeListener(listener))==0)") == LUA_OK);
  NODAL_REQUIRE(run_lua(
             state,
             "assert(params.get('O2Pitch')==60); "
             "assert(params.getText('O2Pitch')=='0'); "
             "local i=params.getInfo('O2Pitch');assert(i.min==0 and i.max==120 "
             "and i.defaultValue==60 and i.isBipolar and not i.isBool); "
             "local c=params.getInfo('Cutoff');assert(c.max==127); "
             "params.set('O2Pitch',72);params.set('O2PitchSens',7);assert("
             "params.get('O2Pitch')==72 and params.get('O2PitchSens')==7); "
             "generic_events={};generic=params.onChange('Cutoff',function(v,t) "
             "table.insert(generic_events,{v,t}) end); "
             "params.set('Cutoff',65);params.set('Cutoff',66);assert(#generic_"
             "events==0)") == LUA_OK);
  NODAL_REQUIRE(access.pitch == 72 && access.sensitivity == 7 && access.cutoff == 66);
  bridge.dispatch_frame();
  NODAL_REQUIRE(
      run_lua(state,
              "assert(#generic_events==2 and generic_events[1][1]==65 and "
              "generic_events[2][1]==66 and "
              "generic_events[2][2]=='66');params.removeListener(generic)") ==
      LUA_OK);
  NODAL_REQUIRE(
      run_lua(state,
              "removed_events=0;local id=params.onChange('Cutoff',function() "
              "removed_events=removed_events+1 "
              "end);params.set('Cutoff',67);params.removeListener(id); "
              "nested_events=0;local_id=params.onChange('Cutoff',function(v) "
              "nested_events=nested_events+1;if v==68 then "
              "params.set('Cutoff',69) end end);params.set('Cutoff',68)") ==
      LUA_OK);
  bridge.dispatch_frame();
  NODAL_REQUIRE(run_lua(state, "assert(removed_events==0 and nested_events==1)") ==
         LUA_OK);
  bridge.dispatch_frame();
  NODAL_REQUIRE(run_lua(state,
                 "assert(nested_events==2);params.removeListener(local_id)") ==
         LUA_OK);
  // Source parameters clamp out-of-range writes. Callback values/text must
  // reflect the effective value, and repeated clamped writes stay silent.
  NODAL_REQUIRE(run_lua(state,
                 "clamped={};local id=params.onChange('Cutoff',function(v,t) "
                 "table.insert(clamped,{v,t}) end);clamp_id=id; "
                 "params.set('Cutoff',math.maxinteger); "
                 "params.set('Cutoff',128); "
                 "assert(params.get('Cutoff')==127); "
                 "params.set('Cutoff',math.mininteger); "
                 "params.set('Cutoff',-1);assert(params.get('Cutoff')==0)") ==
         LUA_OK);
  bridge.dispatch_frame();
  NODAL_REQUIRE(run_lua(state,
                 "assert(#clamped==2 and clamped[1][1]==127 and "
                 "clamped[1][2]=='127' and clamped[2][1]==0 and "
                 "clamped[2][2]=='0');params.removeListener(clamp_id)") ==
         LUA_OK);
  NODAL_REQUIRE(access.log_count == 1);
  NODAL_REQUIRE(access.log_type == pulp_importer_native_nodal::NodalRmlLogType::Info);
  NODAL_REQUIRE(access.log_message == "hello from skin");
  NODAL_REQUIRE(luaL_dostring(state, "return Log.Message(9, 'bad')") != LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return Log.Message(Log.logtype.info)") !=
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return Log.Message(Log.logtype.info, 1)") !=
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "return Log.Message(Log.logtype.info, string.rep('x', 4097))") !=
         LUA_OK);
  NODAL_REQUIRE(access.written == 7);
  access.written = 6;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  NODAL_REQUIRE(luaL_dostring(
             state, "assert(survivor == 1 and current_events == 1)") == LUA_OK);
  access.part = 4;
  access.written = 5;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  NODAL_REQUIRE(luaL_dostring(state, "assert(part_events == 1 and part_seen == 4); "
                              "assert(current_events == 2)") == LUA_OK);
  access.written = 6;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  NODAL_REQUIRE(luaL_dostring(state, "assert(current_events == 3)") == LUA_OK);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "assert(select('#', params.removeListener(part_id)) == 0); "
             "assert(select('#', params.removeListener(current_id)) == 0); "
             "assert(select('#', params.removeListener(survivor_id)) == 0)") ==
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "timeout_id = params.onChange('Lfo2Dest', "
                              "function() while true do end end)") == LUA_OK);
  access.written = 7;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "assert(select('#', params.removeListener(timeout_id)) == 0)") ==
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state,
                       "param_reseen = 0; "
                       "re_param_id = params.onChange('Lfo2Dest', function() "
                       "params.removeListener(re_param_id); "
                       "params.onChange('Lfo2Dest', function() param_reseen = "
                       "param_reseen + 1 end); "
                       "error('expected parameter callback failure') end)") ==
         LUA_OK);
  access.written = 8;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  access.written = 6;
  NODAL_REQUIRE(bridge.dispatch_frame() == 0);
  NODAL_REQUIRE(luaL_dostring(state, "assert(param_reseen == 1)") == LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return params.set('Unknown', 1)") != LUA_OK);
  NODAL_REQUIRE(run_lua(state, "params.set('Lfo2Dest_value', 9); "
                        "assert(params.get('Lfo2Dest')==8); "
                        "params.set('Lfo2Dest_value', math.maxinteger); "
                        "assert(params.get('Lfo2Dest')==8)") == LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return params.getText('Lfo2Dest', 3)") !=
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return params.get('Lfo2Dest_value', 3)") !=
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return params.set('Lfo2Dest_value', 7, 3)") !=
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state, "return params.getInfo('Unknown')") != LUA_OK);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "assert(select('#',skinvars.set('theme', 'dark', 'global'))==0); "
             "assert(skinvars.get('theme', 'global') == 'dark'); "
             "assert(skinvars.get('theme') == 'dark'); "
             "assert(select('#',skinvars.set('theme', 'teal'))==0); "
             "assert(skinvars.get('theme') == 'teal'); "
             "assert(skinvars.get('theme', 'global') == 'dark'); "
             "assert(skinvars.remove('theme')); "
             "assert(skinvars.get('theme') == 'dark'); "
             "assert(skinvars.remove('theme', 'global')); "
             "assert(skinvars.get('theme') == nil)") == LUA_OK);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "for i = 1, 64 do "
             "local ok = pcall(function() skinvars.set('bad' .. i, {}) end); "
             "assert(not ok); "
             "end; "
             "assert(select('#',skinvars.set('after-rejections', 1))==0)") ==
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(
             state, "on_count, off_count = 0, 0; "
                    "on_id = midi.onNoteOn(function(note, velocity, channel) "
                    "on_count = note + velocity + channel end); "
                    "off_id = midi.onNoteOff(function(note, channel) "
                    "off_count = note + channel end)") == LUA_OK);
  access.pending =
      pulp_importer_native_nodal::NodalRmlMidiNote{true, 60, 100, 2};
  NODAL_REQUIRE(bridge.dispatch_midi() == 1);
  access.pending =
      pulp_importer_native_nodal::NodalRmlMidiNote{false, 60, 0, 2};
  NODAL_REQUIRE(bridge.dispatch_midi() == 1);
  NODAL_REQUIRE(luaL_dostring(
             state,
             "assert(on_count == 162 and off_count == 62); "
             "midi.removeListener(on_id); midi.removeListener(off_id)") ==
         LUA_OK);
  NODAL_REQUIRE(luaL_dostring(state,
                       "re_seen = 0; "
                       "re_id = midi.onNoteOn(function() "
                       "midi.removeListener(re_id); "
                       "midi.onNoteOn(function() re_seen = re_seen + 1 end); "
                       "error('expected callback failure') end)") == LUA_OK);
  access.pending =
      pulp_importer_native_nodal::NodalRmlMidiNote{true, 61, 100, 2};
  NODAL_REQUIRE(bridge.dispatch_midi() == 1);
  access.pending =
      pulp_importer_native_nodal::NodalRmlMidiNote{true, 62, 100, 2};
  NODAL_REQUIRE(bridge.dispatch_midi() == 1);
  NODAL_REQUIRE(luaL_dostring(state, "assert(re_seen == 1)") == LUA_OK);
  NODAL_REQUIRE(
      luaL_dostring(state, "midi.onNoteOn(function() while true do end end)") ==
      LUA_OK);
  access.pending =
      pulp_importer_native_nodal::NodalRmlMidiNote{true, 63, 100, 2};
  NODAL_REQUIRE(bridge.dispatch_midi() == 1);
  bridge.uninstall();
  lua_close(state);

  DivergentAccess divergent;
  state = luaL_newstate();
  NODAL_REQUIRE(state);
  luaL_openlibs(state);
  pulp_importer_native_nodal::NodalRmlLuaBridge divergent_bridge(divergent);
  divergent_bridge.install(state);
  NODAL_REQUIRE(luaL_dostring(state, "return params.set('Lfo2Dest_value', 7)") !=
         LUA_OK);
  divergent_bridge.uninstall();
  lua_close(state);
  return 0;
}
