#pragma once
#include "nodal_midi_state.hpp"
#include "nodal_skin_variable_config.hpp"
#include "nodal_test_require.hpp"

inline void test_nodal_skin_persistence() {
  using namespace pulp_importer_native_nodal;
  using Store = NodalSkinVariables;
  const Store::Values original{{"count", int64_t{-42}},
                               {"text", std::string("001")}};
  const auto encoded = nodal_encode_skin_state(original);
  NODAL_REQUIRE(encoded && encoded->size() > 16);
  NODAL_REQUIRE(nodal_decode_skin_state(*encoded) == original);
  for (size_t n = 1; n < encoded->size(); ++n)
    NODAL_REQUIRE(!nodal_decode_skin_state(std::span(*encoded).first(n)));
  auto bad = *encoded;
  bad.push_back(0);
  NODAL_REQUIRE(!nodal_decode_skin_state(bad));
  bad = *encoded;
  bad[4] = 2;
  NODAL_REQUIRE(!nodal_decode_skin_state(bad));
  bad = *encoded;
  bad[16] = 255;
  NODAL_REQUIRE(!nodal_decode_skin_state(bad));
  NODAL_REQUIRE(nodal_encode_skin_state({})->empty());
  NODAL_REQUIRE(nodal_decode_skin_state(*nodal_encode_skin_state({}, true))->empty());
  NODAL_REQUIRE(std::get<int64_t>(nodal_skin_value_parse("i-42")) == -42);
  NODAL_REQUIRE(std::get<int64_t>(nodal_skin_value_parse("i+42tail")) == 42);
  NODAL_REQUIRE(std::get<int64_t>(nodal_skin_value_parse("iBAD")) == 0);
  NODAL_REQUIRE(std::get<int64_t>(nodal_skin_value_parse("i99999999999999999999")) ==
         0);
  NODAL_REQUIRE(std::get<std::string>(nodal_skin_value_parse("unprefixed")) ==
         "unprefixed");
  Store store;
  store.set("old", int64_t{1});
  store.set("count", int64_t{-42});
  auto observer = store.subscribe();
  NODAL_REQUIRE(store.restore_instance(original));
  NODAL_REQUIRE(!store.get("old") && store.snapshot() == original);
  auto batch = store.take(observer);
  NODAL_REQUIRE(batch.events.size() == 2);
  NODAL_REQUIRE(batch.events[0].name == "count" && batch.events[1].name == "text");
  NODAL_REQUIRE(store.restore_instance({}) && store.snapshot().empty());
  const std::vector<uint8_t> dsp{0xf0, 0x33, 0xf7};
  const auto envelope = nodal_encode_midi_state(dsp, "in", "out", *encoded);
  NODAL_REQUIRE(envelope);
  const auto decoded = nodal_decode_midi_state(*envelope);
  NODAL_REQUIRE(decoded.error == NodalMidiStateError::None &&
         !decoded.skinvars.empty());
  NODAL_REQUIRE(nodal_decode_skin_state(decoded.skinvars) == original);
  for (size_t n = 1; n < envelope->size(); ++n)
    NODAL_REQUIRE(nodal_decode_midi_state(std::span(*envelope).first(n)).error !=
           NodalMidiStateError::None);
  bad = *envelope;
  bad.back() = 0; // A string payload may legally contain NUL.
  bad[bad.size() - encoded->size() + 4] = 2;
  NODAL_REQUIRE(nodal_decode_midi_state(bad).error ==
         NodalMidiStateError::InvalidLength);
  NODAL_REQUIRE(nodal_decode_midi_state(nodal_encode_midi_state(dsp, "", "").value())
             .skinvars.empty());
#if defined(__APPLE__) || defined(__linux__)
  auto folder =
      std::filesystem::temp_directory_path() / "nodal-skinvars-XXXXXX";
  std::string directory = folder.string();
  NODAL_REQUIRE(::mkdtemp(directory.data()));
  const auto path = std::filesystem::path(directory) / "globals";
  Store first, second;
  NODAL_REQUIRE(nodal_configure_skin_variables(first, path));
  NODAL_REQUIRE(nodal_configure_skin_variables(second, path));
  NODAL_REQUIRE(first.set("a", int64_t{9}, Store::Scope::global));
  NODAL_REQUIRE(!second.get("a")); // Existing processors do not live-reload config.
  NODAL_REQUIRE(second.set("b", std::string("007"), Store::Scope::global));
  Store reopened;
  NODAL_REQUIRE(nodal_configure_skin_variables(reopened, path));
  NODAL_REQUIRE(std::get<int64_t>(*reopened.get("a")) == 9);
  NODAL_REQUIRE(std::get<std::string>(*reopened.get("b")) == "007");
  NODAL_REQUIRE(reopened.remove("a", Store::Scope::global));
  Store after_remove;
  NODAL_REQUIRE(nodal_configure_skin_variables(after_remove, path));
  NODAL_REQUIRE(!after_remove.get("a") && after_remove.get("b"));
  const auto lock_path = path.string() + ".lock";
  const int fd = ::open(lock_path.c_str(), O_RDWR);
  NODAL_REQUIRE(fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0);
  NODAL_REQUIRE(!first.set("locked", int64_t{3}, Store::Scope::global));
  NODAL_REQUIRE(!first.get("locked"));
  ::flock(fd, LOCK_UN);
  ::close(fd);
  {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << "corrupt";
  }
  NODAL_REQUIRE(!first.set("corrupt-proof", int64_t{4}, Store::Scope::global));
  NODAL_REQUIRE(!first.get("corrupt-proof"));
  std::filesystem::remove(path);
  std::filesystem::remove(lock_path);
  std::filesystem::remove(directory);
#endif
}
