// NodalRoutingMatrix: the original's defaults, .mmcfg text and MiRM bytes,
// through the original's own synthLib::MidiRoutingMatrix.

#include "nodal_engine_state.hpp"
#include "nodal_routing_matrix.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace pulp_importer_native_nodal;
using Source = NodalRoutingMatrix::Source;
using Type = NodalRoutingMatrix::EventType;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "routing failure %d: %s\n", __LINE__, #x);           \
      return 1;                                                                \
    }                                                                          \
  } while (false)

int main() {
  NodalRoutingMatrix matrix;
  // The original's defaults.
  CHECK(matrix == synthLib::MidiRoutingMatrix{});
  CHECK(matrix.enabled(Source::Host, Source::Device, Type::Note));
  CHECK(matrix.enabled(Source::Physical, Source::Editor, Type::Controller));
  CHECK(matrix.enabled(Source::Device, Source::Physical, Type::SysEx));
  CHECK(!matrix.enabled(Source::Device, Source::Host, Type::Note));
  CHECK(!matrix.enabled(Source::Editor, Source::Physical, Type::Controller));
  CHECK(!matrix.enabled(Source::Unknown, Source::Device, Type::Note));

  // Event classification is the original's.
  CHECK(NodalRoutingMatrix::type_of(0x93, false) == Type::Note);
  CHECK(NodalRoutingMatrix::type_of(0x83, false) == Type::Note);
  CHECK(NodalRoutingMatrix::type_of(0xB0, false) == Type::Controller);
  CHECK(NodalRoutingMatrix::type_of(0xE5, false) == Type::PitchBend);
  CHECK(NodalRoutingMatrix::type_of(0xC0, false) == Type::ProgramChange);
  CHECK(NodalRoutingMatrix::type_of(0xA0, false) == Type::PolyPressure);
  CHECK(NodalRoutingMatrix::type_of(0xD0, false) == Type::Aftertouch);
  CHECK(NodalRoutingMatrix::type_of(0xF8, false) == Type::Other);
  CHECK(NodalRoutingMatrix::type_of(0xF0, true) == Type::SysEx);

  // A cell edit is visible to readers and to the generation counter.
  const auto before = matrix.generation();
  matrix.set_enabled(Source::Host, Source::Device, Type::PitchBend, false);
  CHECK(!matrix.enabled(Source::Host, Source::Device, Type::PitchBend));
  CHECK(matrix.enabled(Source::Host, Source::Device, Type::Note));
  CHECK(matrix.generation() != before);

  // .mmcfg text: identical to what the original's writeToFile puts in a file.
  const auto dir = std::filesystem::temp_directory_path() / "nodal-routing-test";
  std::filesystem::create_directories(dir);
  const auto file = (dir / "edited.mmcfg").string();
  CHECK(matrix.snapshot().writeToFile(file));
  std::ifstream in(file);
  const std::string original_text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  CHECK(matrix.to_text() == original_text);
  CHECK(original_text.find("route_Host_Device_PitchBend = 0") != std::string::npos);

  // Text round trip into a default matrix, and the original's reader agrees.
  NodalRoutingMatrix restored;
  CHECK(!(restored == matrix.snapshot()));
  CHECK(restored.from_text(original_text));
  CHECK(restored == matrix.snapshot());
  synthLib::MidiRoutingMatrix reread;
  CHECK(reread.readFromFile(file) && reread == matrix.snapshot());
  CHECK(!restored.from_text("not a preset\n"));
  CHECK(restored == matrix.snapshot());  // a rejected text changes nothing

  // MiRM bytes through the engine state.
  const auto bytes = matrix.bytes();
  const auto encoded = nodal_encode_engine_state(NodalResamplerMode::MameHq, 1.0f, 1.0f, bytes);
  const auto decoded = nodal_decode_engine_state(encoded);
  CHECK(decoded && decoded->routing && decoded->routing->size() == bytes.size());
  NodalRoutingMatrix from_state;
  CHECK(from_state.set_bytes(*decoded->routing));
  CHECK(from_state == matrix.snapshot());
  CHECK(!from_state.set_bytes(std::span<const uint8_t>(bytes.data(), 5)));
  std::filesystem::remove_all(dir);
  std::puts("NODAL_ROUTING_MATRIX_PASS defaults types edit mmcfg-text state-bytes");
  return 0;
}
