#pragma once

// The original's MIDI routing matrix (synthLib::MidiRoutingMatrix, reused
// as is): for every source x destination (Device, Editor, Host, Physical,
// plus Unknown and Internal) a mask of event types (Note, SysEx, Controller,
// PolyPressure, Aftertouch, PitchBend, ProgramChange, Other). Its defaults,
// its .mmcfg text (key = value lines) and its MiRM state bytes are the
// original's.
//
// This wrapper adds what the port's threads need: the UI thread edits, the
// audio thread and the emulator worker read, so the cells are atomics and a
// read never locks. Edits are per cell; a whole-matrix assign (preset, state
// load) is not atomic across cells, which only matters for the instant it
// takes and matches the original, whose matrix is a plain array read by its
// audio thread.

#include "baseLib/configFile.h"
#include "nodal_settings_engine.hpp"
#include "synthLib/midiRoutingMatrix.h"
#include "synthLib/midiTypes.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

// The Settings page names sources and event types by its own enums
// (nodal_settings_engine.hpp); these are the only conversions to synthLib's.
// Page sources Device/Editor/Host/Physical are synthLib's 1..4; page event
// types are synthLib's bits in order.
constexpr synthLib::MidiEventSource nodal_matrix_source(NodalMidiSource source) {
  return static_cast<synthLib::MidiEventSource>(static_cast<uint8_t>(source) + 1);
}
constexpr synthLib::MidiRoutingMatrix::EventType nodal_matrix_type(NodalMidiEventType type) {
  return static_cast<synthLib::MidiRoutingMatrix::EventType>(1u << static_cast<uint8_t>(type));
}
static_assert(nodal_matrix_source(NodalMidiSource::Device) == synthLib::MidiEventSource::Device);
static_assert(nodal_matrix_source(NodalMidiSource::Editor) == synthLib::MidiEventSource::Editor);
static_assert(nodal_matrix_source(NodalMidiSource::Host) == synthLib::MidiEventSource::Host);
static_assert(nodal_matrix_source(NodalMidiSource::Physical) == synthLib::MidiEventSource::Physical);
static_assert(nodal_matrix_type(NodalMidiEventType::Note) == synthLib::MidiRoutingMatrix::EventType::Note);
static_assert(nodal_matrix_type(NodalMidiEventType::SysEx) == synthLib::MidiRoutingMatrix::EventType::SysEx);
static_assert(nodal_matrix_type(NodalMidiEventType::Controller) ==
              synthLib::MidiRoutingMatrix::EventType::Controller);
static_assert(nodal_matrix_type(NodalMidiEventType::PolyPressure) ==
              synthLib::MidiRoutingMatrix::EventType::PolyPressure);
static_assert(nodal_matrix_type(NodalMidiEventType::Aftertouch) ==
              synthLib::MidiRoutingMatrix::EventType::Aftertouch);
static_assert(nodal_matrix_type(NodalMidiEventType::PitchBend) ==
              synthLib::MidiRoutingMatrix::EventType::PitchBend);
static_assert(nodal_matrix_type(NodalMidiEventType::ProgramChange) ==
              synthLib::MidiRoutingMatrix::EventType::ProgramChange);
static_assert(nodal_matrix_type(NodalMidiEventType::Other) == synthLib::MidiRoutingMatrix::EventType::Other);

class NodalRoutingMatrix final {
public:
  using Source = synthLib::MidiEventSource;
  using EventType = synthLib::MidiRoutingMatrix::EventType;
  static constexpr uint32_t kSize = synthLib::MidiRoutingMatrix::Size;
  static constexpr std::size_t kCells = std::size_t(kSize) * kSize;

  NodalRoutingMatrix() { assign(synthLib::MidiRoutingMatrix{}); }

  // Any thread. False for Unknown/Internal endpoints, as nothing routes there.
  bool enabled(Source source, Source destination, EventType type) const noexcept {
    if (source == Source::Unknown || destination == Source::Unknown) return false;
    return (cell(source, destination).load(std::memory_order_relaxed) & static_cast<uint8_t>(type)) != 0;
  }
  bool enabled(const synthLib::SMidiEvent& event, Source destination) const noexcept {
    return enabled(event.source, destination, synthLib::MidiRoutingMatrix::getEventType(event));
  }
  // For a raw short message or SysEx from a source that is not an SMidiEvent.
  static EventType type_of(uint8_t status, bool sysex) noexcept {
    if (sysex) return EventType::SysEx;
    synthLib::SMidiEvent event(Source::Unknown, status, 0, 0);
    return synthLib::MidiRoutingMatrix::getEventType(event);
  }

  // UI thread.
  void set_enabled(Source source, Source destination, EventType type, bool on) noexcept {
    auto& c = cell(source, destination);
    const auto bits = static_cast<uint8_t>(type);
    if (on) c.fetch_or(bits, std::memory_order_relaxed);
    else c.fetch_and(static_cast<uint8_t>(~bits), std::memory_order_relaxed);
    generation_.fetch_add(1, std::memory_order_release);
  }

  synthLib::MidiRoutingMatrix snapshot() const {
    synthLib::MidiRoutingMatrix result;
    for (uint32_t s = 0; s < kSize; ++s)
      for (uint32_t d = 0; d < kSize; ++d)
        for (uint32_t e = 1; e <= static_cast<uint32_t>(EventType::Last); e <<= 1)
          result.setEnabled(static_cast<Source>(s), static_cast<Source>(d), static_cast<EventType>(e),
                            (cells_[s * kSize + d].load(std::memory_order_relaxed) & e) != 0);
    return result;
  }

  void assign(const synthLib::MidiRoutingMatrix& matrix) noexcept {
    for (uint32_t s = 0; s < kSize; ++s)
      for (uint32_t d = 0; d < kSize; ++d)
        cells_[s * kSize + d].store(static_cast<uint8_t>(matrix.get(static_cast<Source>(s), static_cast<Source>(d))),
                                    std::memory_order_relaxed);
    generation_.fetch_add(1, std::memory_order_release);
  }

  bool operator==(const synthLib::MidiRoutingMatrix& other) const { return snapshot() == other; }

  // The original's MiRM chunk payload: one byte per cell, source-major.
  std::array<uint8_t, kCells> bytes() const noexcept {
    std::array<uint8_t, kCells> out{};
    for (std::size_t i = 0; i < kCells; ++i) out[i] = cells_[i].load(std::memory_order_relaxed);
    return out;
  }
  bool set_bytes(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() != kCells) return false;
    for (std::size_t i = 0; i < kCells; ++i) cells_[i].store(bytes[i], std::memory_order_relaxed);
    generation_.fetch_add(1, std::memory_order_release);
    return true;
  }

  // The original's .mmcfg text, written through baseLib::ConfigFile's own
  // layout ("key = value" lines) and read with its parsing rules (trimmed,
  // '#' and ';' comments). A text naming no route at all is rejected.
  std::string to_text() const {
    baseLib::ConfigFile file;
    snapshot().writeToFile(file);
    std::ostringstream out;
    for (const auto& [key, value] : file.getArgsWithValues()) out << key << " = " << value << "\n";
    return out.str();
  }
  bool from_text(const std::string& text) {
    baseLib::ConfigFile file;
    std::istringstream in(text);
    std::string line;
    const auto trim = [](std::string s) {
      const auto ws = [](char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; };
      while (!s.empty() && ws(s.front())) s.erase(s.begin());
      while (!s.empty() && ws(s.back())) s.pop_back();
      return s;
    };
    while (std::getline(in, line)) {
      if (line.empty() || line.front() == '#' || line.front() == ';') continue;
      const auto eq = line.find('=');
      if (eq == std::string::npos) continue;
      file.add(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
    }
    bool any_route = false;
    for (const auto& [key, value] : file.getArgsWithValues())
      any_route |= key.rfind("route_", 0) == 0;
    if (!any_route) return false;
    auto matrix = snapshot();
    if (!matrix.readFromFile(file)) return false;
    assign(matrix);
    return true;
  }

  uint64_t generation() const noexcept { return generation_.load(std::memory_order_acquire); }

private:
  std::atomic<uint8_t>& cell(Source source, Source destination) noexcept {
    return cells_[static_cast<uint32_t>(source) * kSize + static_cast<uint32_t>(destination)];
  }
  const std::atomic<uint8_t>& cell(Source source, Source destination) const noexcept {
    return cells_[static_cast<uint32_t>(source) * kSize + static_cast<uint32_t>(destination)];
  }

  std::array<std::atomic<uint8_t>, kCells> cells_{};
  std::atomic<uint64_t> generation_{0};
};

}  // namespace pulp_importer_native_nodal
