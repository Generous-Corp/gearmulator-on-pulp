"""Static contract tests for the explicit-part native control seam.

These tests intentionally inspect the lowered source because the proof adapter
is built only in the dedicated Gearmulator checkout.
"""
from pathlib import Path
import re

SRC = Path(__file__).with_name("native_nodal_processor.cpp").read_text()

def test_event_is_fixed_and_explicit():
    body = re.search(r"struct NodalPartControlEvent \{(.*?)\n\};", SRC, re.S).group(1)
    assert all(x in body for x in ("uint8_t part", "uint8_t cc", "uint8_t value", "source", "kind"))
    assert "std::vector" not in body

def test_worker_uses_create_part_cc_off_callback():
    assert "n2x::State::createPartCC(control.part, event)" in SRC
    assert "candidate->part_controls" in SRC

def test_host_midi_has_no_native_marker_translation():
    host_loop = SRC[SRC.index("// Host MIDI remains ordinary MIDI"):SRC.index("candidate->midi.erase", SRC.index("// Host MIDI remains ordinary MIDI"))]
    assert "createPartCC" not in host_loop
    assert "event.b == 81" not in host_loop

def test_packed_and_filter_state_are_part_aware():
    assert "std::array<uint8_t, 4> sync_ring_distortion_" in SRC
    assert "apply_filter_type_state(uint8_t part, uint8_t value)" in SRC
    assert "extractSingleFromMulti(single, multi, part)" in SRC

def test_ui_submission_captures_selected_part_and_editor_source():
    assert "part_control_events_.push_back({selected_part" in SRC
    assert "synthLib::MidiEventSource::Editor" in SRC
