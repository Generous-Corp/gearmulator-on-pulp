#include "nodal_rml_combo_text.hpp"

#include "nodal_test_require.hpp"
#include <cstdio>

using namespace pulp_importer_native_nodal;

int main() {
  NODAL_REQUIRE(nodal_rml_combo_text("PerfMidiChannelA", 0) == "1");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfMidiChannelA", 15) == "16");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfMidiChannelA", 16) == "Off");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfLfo1SyncA", 3) == "1/2");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfFilterEnvTriggerNoteNumberA", 23) == "B-1");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfMorfTriggerNoteNumberA", 24) == "C0");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfAmpEnvTriggerNoteNumberD", 127) == "G8");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfFilterEnvTriggerNoteNumberA", 22).empty());
  // The processor and the combo text path must resolve every source spelling
  // to the same manifest id (the processor once lacked the NoteNumber alias).
  NODAL_REQUIRE(nodal_rml_performance_id("PerfFilterEnvTriggerNoteNumberB") == "perf_filter_trigger_note_b");
  NODAL_REQUIRE(nodal_rml_performance_id("PerfAmpEnvTriggerNoteNumberC") == "perf_amp_trigger_note_c");
  NODAL_REQUIRE(nodal_rml_performance_id("PerfMorfTriggerNoteNumberD") == "perf_morph_trigger_note_d");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfSplitPoint", 0) == "C-2");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfSplitPoint", 64) == "E3");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfSplitPoint", 127) == "G8");
  NODAL_REQUIRE(nodal_rml_combo_text("PerfOutModeAB", 0) == "A & B Mono/Stereo");
  NODAL_REQUIRE(nodal_rml_combo_binding("", "PerfOutModeAB") == "perf_output_mode_ab");
  NODAL_REQUIRE(nodal_rml_combo_binding("", "PerfOutModeCD") == "perf_output_mode_cd");
  NODAL_REQUIRE(nodal_rml_combo_binding("PerfSplitPoint", "PerfOutModeAB") == "PerfSplitPoint");
  NODAL_REQUIRE(nodal_rml_combo_text("perf_output_mode_ab", 3) == "A to A / B to B");
  NODAL_REQUIRE(nodal_rml_combo_text("perf_output_mode_cd", 4) == "C to C / D to D");
  for (const auto* id : {"MidiIn", "MidiOut", "RomSelector", "Unknown"})
    NODAL_REQUIRE(nodal_rml_combo_binding("", id).empty());
  NODAL_REQUIRE(nodal_rml_combo_text("MidiIn", 0).empty());
  NODAL_REQUIRE(nodal_rml_combo_text("PerfMidiChannelA", 17).empty());
  std::puts("NODAL_RML_COMBO_TEXT_PASS");
}
