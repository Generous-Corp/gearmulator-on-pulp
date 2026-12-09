#!/usr/bin/env python3
"""Contract checks for the lowered native performance-page slice."""
import json
from pathlib import Path

ROOT = Path(__file__).parent
data = json.loads((ROOT / "nodal_performance_manifest.json").read_text())
controls = data["controls"]
assert data["schema_version"] == 1
assert [c["id"] for c in controls] == [
    "perf_midi_channel_a", "perf_midi_channel_b", "perf_midi_channel_c", "perf_midi_channel_d",
    "perf_master_tune", "perf_bend_range", "perf_unison_detune", "perf_keyboard_split", "perf_split_point",
    "perf_filter_trigger_a", "perf_filter_trigger_b", "perf_filter_trigger_c", "perf_filter_trigger_d",
    "perf_amp_trigger_a", "perf_amp_trigger_b", "perf_amp_trigger_c", "perf_amp_trigger_d",
    "perf_filter_trigger_midi_channel_a", "perf_filter_trigger_midi_channel_b",
    "perf_filter_trigger_midi_channel_c", "perf_filter_trigger_midi_channel_d",
    "perf_filter_trigger_note_a", "perf_filter_trigger_note_b",
    "perf_filter_trigger_note_c", "perf_filter_trigger_note_d",
    "perf_amp_trigger_midi_channel_a", "perf_amp_trigger_midi_channel_b",
    "perf_amp_trigger_midi_channel_c", "perf_amp_trigger_midi_channel_d",
    "perf_amp_trigger_note_a", "perf_amp_trigger_note_b",
    "perf_amp_trigger_note_c", "perf_amp_trigger_note_d",
    "perf_lfo1_sync_a", "perf_lfo1_sync_b", "perf_lfo1_sync_c", "perf_lfo1_sync_d",
    "perf_lfo2_sync_a", "perf_lfo2_sync_b", "perf_lfo2_sync_c", "perf_lfo2_sync_d",
    "perf_morph_trigger_a", "perf_morph_trigger_b", "perf_morph_trigger_c", "perf_morph_trigger_d",
    "perf_morph_trigger_midi_channel_a", "perf_morph_trigger_midi_channel_b",
    "perf_morph_trigger_midi_channel_c", "perf_morph_trigger_midi_channel_d",
    "perf_morph_trigger_note_a", "perf_morph_trigger_note_b",
    "perf_morph_trigger_note_c", "perf_morph_trigger_note_d",
    "perf_output_mode_ab", "perf_output_mode_cd",
    "perf_channel_pressure_amount_a", "perf_channel_pressure_amount_b",
    "perf_channel_pressure_amount_c", "perf_channel_pressure_amount_d",
    "perf_channel_pressure_dest_a", "perf_channel_pressure_dest_b",
    "perf_channel_pressure_dest_c", "perf_channel_pressure_dest_d",
    "perf_expression_pedal_amount_a", "perf_expression_pedal_amount_b",
    "perf_expression_pedal_amount_c", "perf_expression_pedal_amount_d",
    "perf_expression_pedal_dest_a", "perf_expression_pedal_dest_b",
    "perf_expression_pedal_dest_c", "perf_expression_pedal_dest_d",
]
assert [c["route"] for c in controls] == [
    "midi_channel_a", "midi_channel_b", "midi_channel_c", "midi_channel_d",
    "master_tune", "bend_range", "unison_detune", "keyboard_split", "keyboard_split_point",
    "filter_trigger_a", "filter_trigger_b", "filter_trigger_c", "filter_trigger_d",
    "amp_trigger_a", "amp_trigger_b", "amp_trigger_c", "amp_trigger_d",
    "filter_trigger_midi_channel_a", "filter_trigger_midi_channel_b",
    "filter_trigger_midi_channel_c", "filter_trigger_midi_channel_d",
    "filter_trigger_note_a", "filter_trigger_note_b",
    "filter_trigger_note_c", "filter_trigger_note_d",
    "amp_trigger_midi_channel_a", "amp_trigger_midi_channel_b",
    "amp_trigger_midi_channel_c", "amp_trigger_midi_channel_d",
    "amp_trigger_note_a", "amp_trigger_note_b",
    "amp_trigger_note_c", "amp_trigger_note_d",
    "lfo1_sync_a", "lfo1_sync_b", "lfo1_sync_c", "lfo1_sync_d",
    "lfo2_sync_a", "lfo2_sync_b", "lfo2_sync_c", "lfo2_sync_d",
    "morph_trigger_a", "morph_trigger_b", "morph_trigger_c", "morph_trigger_d",
    "morph_trigger_midi_channel_a", "morph_trigger_midi_channel_b",
    "morph_trigger_midi_channel_c", "morph_trigger_midi_channel_d",
    "morph_trigger_note_a", "morph_trigger_note_b",
    "morph_trigger_note_c", "morph_trigger_note_d",
    "output_mode_ab", "output_mode_cd",
    "channel_pressure_amount_a", "channel_pressure_amount_b",
    "channel_pressure_amount_c", "channel_pressure_amount_d",
    "channel_pressure_dest_a", "channel_pressure_dest_b",
    "channel_pressure_dest_c", "channel_pressure_dest_d",
    "expression_pedal_amount_a", "expression_pedal_amount_b",
    "expression_pedal_amount_c", "expression_pedal_amount_d",
    "expression_pedal_dest_a", "expression_pedal_dest_b",
    "expression_pedal_dest_c", "expression_pedal_dest_d",
]
assert controls[0]["min"] == 0 and controls[0]["max"] == 16 and controls[0]["option_count"] == 17
assert controls[4]["min"] == -99 and controls[4]["max"] == 99
assert controls[5]["min"] == 0 and controls[5]["max"] == 8
assert controls[6]["min"] == 0 and controls[6]["max"] == 8 and controls[6]["option_count"] == 9
assert controls[7]["kind"] == "toggle"
assert controls[8]["option_count"] == 128
assert all(c["kind"] == "toggle" for c in controls[9:17])
header = (ROOT / "nodal_performance_manifest.hpp").read_text()
assert controls[17]["min"] == 0 and controls[17]["max"] == 15 and controls[17]["default"] == 0
assert controls[21]["min"] == 23 and controls[21]["max"] == 127
assert controls[25]["min"] == 0 and controls[25]["max"] == 15
assert controls[29]["min"] == 23 and controls[29]["max"] == 127
assert controls[33]["min"] == 0 and controls[33]["max"] == 7 and controls[33]["option_count"] == 8
assert controls[37]["min"] == 0 and controls[37]["max"] == 7 and controls[37]["option_count"] == 8
assert all(c["options"] == ["Off", "2/1", "1/1", "1/2", "1/4", "1/8", "1/8.", "1/16"]
           for c in controls[33:41])
assert all(c["kind"] == "toggle" for c in controls[41:45])
assert controls[45]["min"] == 0 and controls[45]["max"] == 15
assert controls[49]["min"] == 23 and controls[49]["max"] == 127
assert controls[53]["options"] == ["A & B Mono/Stereo", "A & B Mono", "A & B Alternating", "A to A / B to B"]
assert controls[54]["options"] == ["Same as A & B", "C & D Mono/Stereo", "C & D Mono", "C & D Alternating", "C to C / D to D"]
assert controls[55]["options"] == ["Off", "1", "2", "3", "4", "5", "6", "7"]
assert controls[59]["options"] == ["LFO 1 Amount", "LFO 2 Amount", "Filter Cutoff", "FM Amount", "Osc 2 Pitch"]
assert "std::array<NodalPerformanceSpec, 71>" in header
assert 'const char* options' in header
assert "MultiParam" not in header
print("native Nodal performance manifest tests: PASS (71 controls)")
