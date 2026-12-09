#!/usr/bin/env python3
"""Static guard for the current JUCE-free Nodal bridge seams."""
from pathlib import Path

root = Path(__file__).parent
source = (root / "native_nodal_processor.cpp").read_text()
cmake = (root / "CMakeLists.txt").read_text()
clap_probe = (root / "clap_gui_probe.mm").read_text()

# Bounded worker handoff and resampling.
for needle in (
    "static constexpr std::size_t kSlots = 32;",
    "std::atomic<State> state",
    "compare_exchange_strong(expected, State::Processing",
    "slot.state.store(State::Ready, std::memory_order_release);",
    # The device runs through synthLib::ResamplerInOut on the worker, as in
    # the original's synthLib::Plugin; it renders host-rate audio into a frame
    # ring addressed by stream position, and the slot is freed when rendered.
    "synthLib::ResamplerInOut resampler_;",
    "resampler_.setSamplerates(static_cast<float>(host_sample_rate_), device_->getSamplerate());",
    "resampler_.process(inputs, raw, candidate->midi, candidate->midi_out,",
    "device_->process(in, out, frames, midi_in, midi_out);",
    "resampler_.setResamplerMode(static_cast<synthLib::Resampler::Mode>(mode));",
    "std::vector<synthLib::SMidiEvent> midi_out;",
    "slot.midi_out.reserve(kMaxMidi);",
    "candidate->midi_out.clear();",
    "publish_rendered(*candidate);",
    "candidate->state.store(State::Free, std::memory_order_release);",
    "produced_.store(worker_produced_, std::memory_order_release);",
    # Output gain: every bus after the emulator, stored in GAIN, restored without a ramp.
    "output_gain_.process(channels.data(), count, frames);",
    "nodal_encode_engine_state(resampler_mode(), output_gain_.target_linear(), 1.0f,",
    "(void)routing_.set_bytes(*engine->routing);",
    "output_gain_.restore_linear(*engine->output_gain);",
    "output_gain_.prepare(context.sample_rate);",
    "slot.generation = generation_.load",
    "generation_.fetch_add(1",
    "bool momentary_action_ready() const noexcept",
    "slot.has_device_traffic",
    "momentary_barrier_ready",
    "!midi_in.empty()",
):
    assert needle in source, needle
# The former linear interpolation at the callback must not come back.
for gone in ("kDeviceSampleRate", "resampler_phase", "next_submit_phase_", "resampler_history_"):
    assert gone not in source, gone

# Current explicit-part and packed control lowering.
for needle in (
    "struct NodalPartControlEvent",
    "std::vector<NodalPartControlEvent> part_controls;",
    "slot.part_controls.reserve(kNodalHostSurface.size());",
    "State::createPartCC",
    "sync_ring_distortion_",
    "event.b = 35",
    "event.c = sync_ring_distortion_[control.part] & 0x03",
    "getOffsetInSingleDump(n2x::Sync)",
    "apply_filter_type_state",
    "part_control_events_.reserve(kNodalHostSurface.size());",
):
    assert needle in source, needle
assert source.count("event.b = 35") >= 2
assert source.count("event.c = sync_ring_distortion_[control.part] & 0x03") >= 2

# Conditional feedback and Store admission.
for needle in (
    "capture_feedback_baselines",
    "set_value_rt_if_baseline",
    "kParameterSnapshotSlots = kSlots",
    "store_revisions_, &admitted_controls",
    "NodalStoreEventRevision",
    "nodal_store_selection",
):
    assert needle in source, needle

# Browser selection and LCD text must not be process-global: Store completion
# in one plugin instance must not retag another instance's UI.
for needle in (
    "std::atomic<int> patch_selection{-1};",
    "std::string active_patch_name;",
    "context_->patch_selection",
    "context->patch_selection",
    "request_nodal_patch_name_repaint(context)",
):
    assert needle in source, needle
assert "g_nodal_patch_selection" not in source
assert "g_nodal_active_patch_name" not in source

# Native UI controls and authored assets.
for needle in (
    '"nodal.page_surface"', '"nodal.page_tabs"', '"nodal.panic_button"',
    '"nodal.rom_selector"', '"nodal.main_sync_slider"',
    "class NodalHorizontalChoice", "class NodalPanicButton",
    # Page tabs sit over the full-size page surface; without explicit z-order
    # the surface consumes pointer events and every tab appears inert.
    "NodalPageTabs()", "set_z_index(500)",
    "nodal_button_sprite_center", "draw_nodal_led",
    "nodal_arp_hold_feedback", '"nodal_sync_drag"',
    '"nodal_action"', '"nodal_choice_row"',
    "nodal_emulator_button_sysex(n2x::EmuPanic)",
    "kNodalPanicButtonPng, kNodalPanicButtonPngSize",
    "kNodalHSliderPng, kNodalHSliderPngSize",
    "kNodalButtonSpritePng, kNodalButtonSpritePngSize",
    "kNodalRedButtonPng, kNodalRedButtonPngSize",
):
    assert needle in source, needle
assert "canvas.draw_image_from_data_rect(" not in source

# ROM/version and browser/page behavior.
for needle in (
    "std::string nodal_rom_path()",
    "kNodalRomSize = 524288",
    'std::getenv("TUS_DATA_FOLDER")',
    '"The Usual Suspects/NodalRed2x/roms"',
    'factory_id = "nodal.rom_selector"',
    "kNodalProductVersion",
    "class NodalPatchNameLabel",
    "g_nodal_page.store(tab",
):
    assert needle in source, needle

# Build/test surfaces remain wired to the native target and GUI probe.
for needle in ("nord_lead_2x.bin", "NativeNodalProof_AU"):
    assert needle in cmake, needle
for needle in ("PULP_GUI_PROBE_PAGE", "PULP_GUI_PROBE_ROW", "PULP_GUI_PROBE_DRAGS"):
    assert needle in clap_probe, needle

print("native bridge static guard: PASS")
