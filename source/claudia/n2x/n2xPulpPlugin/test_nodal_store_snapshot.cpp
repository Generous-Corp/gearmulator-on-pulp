#include "nodal_store_snapshot.hpp"
#include <cstdio>
#include <cstdlib>

using namespace pulp_importer_native_nodal;
namespace {
void require(bool value, const char* message) {
  if (value) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}
}
int main() {
  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  std::array<n2x::State::SingleDump, 4> programs{};
  for (uint8_t part = 0; part < 4; ++part) {
    auto& program = programs[part];
    n2x::State::createDefaultSingle(program, 0, n2x::SingleDumpBankA);
    n2x::State::changeSingleParameter(program, n2x::Sync, part + 1);
    n2x::State::copySingleToMulti(multi, program, part);
  }
  std::vector<uint8_t> state(multi.begin(), multi.begin() + n2x::g_multiDumpSize);
  const auto original = state;
  const auto volume = n2x::State::createKnobSysex(n2x::KnobType::MasterVol, 255);
  state.insert(state.end(), volume.begin(), volume.end());
  const auto performance = nodal_store_snapshot(state, true, 3);
  require(performance && *performance == original && performance->size() == 715,
          "performance_excludes_appended_controls");
  for (uint8_t part = 0; part < 4; ++part) {
    const auto program = nodal_store_snapshot(state, false, part);
    require(program && program->size() == 139, "program_size");
    require(std::equal(program->begin() + n2x::g_sysexHeaderSize,
                       program->end() - n2x::g_sysexFooterSize,
                       programs[part].begin() + n2x::g_sysexHeaderSize),
            "selected_part_payload");
  }
  require(!nodal_store_snapshot(state, false, 4), "invalid_part");
  require(!nodal_store_snapshot(std::span(state).first(714), true, 0), "truncated_multi");
  state[0] = 0;
  require(!nodal_store_snapshot(state, true, 0), "malformed_multi");
  std::puts("native Nodal Store snapshot: PASS");
}
