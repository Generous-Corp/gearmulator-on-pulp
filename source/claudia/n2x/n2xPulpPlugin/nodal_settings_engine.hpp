#pragma once

// What the Settings pages need from the processor's audio engine, as
// getters and setters plus one capability flag per control. A page shows
// every control the original has; a control whose capability is off is shown
// disabled (and listed as an open gap) until the engine side lands, at which
// point `supports()` returning true for it is the whole change on this side.
//
// Values mirror the original's (jucePluginLib::Processor / synthLib::Plugin):
// latency in extra blocks, output gain as a linear factor, the resampler as
// synthLib::Resampler::Mode, the routing matrix as synthLib::MidiRoutingMatrix
// (event type x source x destination). Every call runs on the UI thread.

#include "nodal_engine_settings.hpp"  // NodalResamplerMode

#include <cstdint>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

enum class NodalSettingsControl : uint8_t {
  // MIDI page
  MidiInputPort,
  MidiOutputPort,
  PanicAllNotesOff,
  PanicNoteOffEveryNote,
  RebootDevice,
  MidiRoutingMatrix,
  // DSP & Audio page
  LatencyBlocks,
  DspClock,
  OutputGain,
  ResamplerMode,
};

// synthLib::MidiEventSource, in the order the matrix shows it
enum class NodalMidiSource : uint8_t { Device = 0, Editor = 1, Host = 2, Physical = 3 };

// synthLib::MidiRoutingMatrix::EventType, in the order the page lists them
enum class NodalMidiEventType : uint8_t {
  Note, SysEx, Controller, PolyPressure, Aftertouch, PitchBend, ProgramChange, Other
};

class NodalSettingsEngine {
 public:
  virtual ~NodalSettingsEngine() = default;

  virtual bool supports(NodalSettingsControl) const { return false; }

  // MIDI
  virtual void panic_all_notes_off() {}
  virtual void panic_note_off_every_note() {}
  virtual void reboot_device() {}
  virtual bool routing_enabled(NodalMidiSource, NodalMidiSource, NodalMidiEventType) const { return false; }
  virtual void set_routing_enabled(NodalMidiSource, NodalMidiSource, NodalMidiEventType, bool) {}
  // The matrix as the original's .mmcfg text, and back. Presets are files in
  // the config folder, read and written by the page.
  virtual std::string routing_matrix_text() const { return {}; }
  virtual bool set_routing_matrix_text(const std::string&) { return false; }

  // DSP & Audio
  virtual uint32_t latency_blocks() const { return 0; }
  virtual bool set_latency_blocks(uint32_t) { return false; }
  virtual uint32_t dsp_clock_percent() const { return 100; }
  virtual uint64_t dsp_clock_hz() const { return 0; }
  virtual bool set_dsp_clock_percent(uint32_t) { return false; }
  virtual float output_gain() const { return 1.0f; }
  virtual void set_output_gain(float) {}
  // The original's default is MameHq. Setting it is a user's choice: the
  // engine also makes it the default for new instances.
  virtual NodalResamplerMode resampler_mode() const { return NodalResamplerMode::MameHq; }
  virtual void set_resampler_mode(NodalResamplerMode) {}
};

// An engine with nothing built yet: every engine-backed control disabled.
class NodalSettingsEngineNone final : public NodalSettingsEngine {};

}  // namespace pulp_importer_native_nodal
