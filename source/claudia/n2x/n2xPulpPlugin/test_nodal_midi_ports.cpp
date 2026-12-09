#include "nodal_physical_midi.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <memory>
using namespace pulp_importer_native_nodal;
using namespace pulp::midi;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "MIDI ports failure %d: %s\n", __LINE__, #x); return 1; } } while (false)
struct FakeState {
  std::vector<MidiPortInfo> inputs, outputs;
  unsigned enumerations = 0, opens = 0, closes = 0;
  bool fail = false;
  MidiSysexCallback sysex;
  bool sysex_before_open = false;
  std::string last_id;
  std::atomic<unsigned> sent{0};
};
struct Input final : MidiInput {
  explicit Input(std::shared_ptr<FakeState> state) : state(std::move(state)) {}
  void set_sysex_callback(MidiSysexCallback cb) override { state->sysex = std::move(cb); }
  bool open(const std::string& id, MidiInputCallback) override {
    state->sysex_before_open = bool(state->sysex);
    ++state->opens; state->last_id = id; return opened = !state->fail;
  }
  void close() override { ++state->closes; opened = false; }
  bool is_open() const override { return opened; }
  std::shared_ptr<FakeState> state; bool opened = false;
};
struct Output final : MidiOutput {
  explicit Output(std::shared_ptr<FakeState> state) : state(std::move(state)) {}
  bool open(const std::string& id) override {
    ++state->opens; state->last_id = id; return opened = !state->fail;
  }
  void close() override { ++state->closes; opened = false; }
  bool is_open() const override { return opened; }
  void send(const MidiEvent&) override { ++state->sent; }
  std::shared_ptr<FakeState> state; bool opened = false;
};
struct System final : MidiSystem {
  explicit System(std::shared_ptr<FakeState> state) : state(std::move(state)) {}
  std::vector<MidiPortInfo> enumerate_inputs() override { ++state->enumerations; return state->inputs; }
  std::vector<MidiPortInfo> enumerate_outputs() override { ++state->enumerations; return state->outputs; }
  std::unique_ptr<MidiInput> create_input() override { return std::make_unique<Input>(state); }
  std::unique_ptr<MidiOutput> create_output() override { return std::make_unique<Output>(state); }
  std::shared_ptr<FakeState> state;
};
int main() {
  const auto input = NodalMidiDirection::Input, output = NodalMidiDirection::Output;
  auto state = std::make_shared<FakeState>();
  {
    NodalPhysicalMidi ports(std::make_unique<System>(state));
    CHECK(ports.snapshot(input, true).ports.empty());
    CHECK(ports.select(input, "")); CHECK(state->opens == 0);
    state->inputs = {{"a", "Same name", true, false}, {"b", "Same name", true, false}};
    state->outputs = {{"out", "Output", false, true}};
    const auto menu = ports.snapshot(input, true);
    CHECK(menu.ports.size() == 2);
    std::swap(state->inputs[0], state->inputs[1]);
    CHECK(ports.select(input, menu.ports[0].id));
    CHECK(state->last_id == "a"); // reordered list cannot redirect stable-id selection
    CHECK(state->sysex_before_open);
    const auto generation = ports.generation();
    const std::vector<uint8_t> sysex{0xf0, 0x33, 1, 2, 0xf7};
    state->sysex(sysex, 1.5);
    unsigned delivered = 0;
    ports.drain_sysex([&](NodalPhysicalSysex::PacketView packet) noexcept {
      if (packet.origin != NodalPhysicalSysex::Origin::Physical || packet.bytes.size() != sysex.size() ||
          !std::equal(packet.bytes.begin(), packet.bytes.end(), sysex.begin()) || packet.timestamp != 1.5)
        return false;
      ++delivered; return true;
    });
    CHECK(delivered == 1);
    auto old_callback = state->sysex;
    CHECK(ports.select(input, "b"));
    CHECK(ports.generation() != generation);
    old_callback(sysex, 1.5);
    CHECK(ports.sysex_counters().stale == 1);
    CHECK(ports.select(input, "a"));
    CHECK(ports.select(output, "out"));
    CHECK(ports.snapshot(input).selected_id == "a");
    CHECK(ports.snapshot(output).selected_id == "out");
    const auto count = state->enumerations;
    for (int i = 0; i < 600; ++i) { ports.snapshot(input); ports.snapshot(output); }
    CHECK(state->enumerations == count); // animation/paint reads do not enumerate
    state->fail = true;
    CHECK(!ports.select(input, "b"));
    CHECK(ports.snapshot(input).selected_id.empty());
    CHECK(!ports.snapshot(input).error.empty());
    CHECK(ports.snapshot(output).selected_id == "out");
    CHECK(ports.select(input, "")); CHECK(ports.snapshot(input).error.empty());
    state->fail = false;
    CHECK(ports.select(input, "a"));
    state->inputs.clear();
    CHECK(ports.snapshot(input, true).selected_id.empty());
    CHECK(!ports.snapshot(input).error.empty());
    const auto opens = state->opens;
    CHECK(!ports.select(input, menu.ports[1].id)); // disappeared since menu opened
    CHECK(state->opens == opens);
    CHECK(ports.select(output, "")); CHECK(ports.snapshot(output).selected_id.empty());

    // Output delivery wakes the sender immediately. The sender's backstop is
    // ten seconds, so delivery inside 200 ms proves the post woke it rather
    // than a timeout (the former fixed 5 ms poll would also pass this; the
    // AU idle-wakeup test is what bounds polling).
    CHECK(ports.select(output, "out"));
    for (int round = 0; round < 20; ++round) {
      std::this_thread::sleep_for(std::chrono::milliseconds(round % 2 ? 1 : 30));  // let it park
      const auto before = state->sent.load();
      const auto start = std::chrono::steady_clock::now();
      ports.send_output(MidiEvent{choc::midi::ShortMessage(0x90, 60, 100), 0, 0.0});
      while (state->sent.load() == before &&
             std::chrono::steady_clock::now() - start < std::chrono::milliseconds(200))
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      CHECK(state->sent.load() == before + 1);
    }
  }
  {
    // Destruction wakes a parked sender promptly instead of waiting out its
    // backstop.
    auto quiet = std::make_shared<FakeState>();
    auto ports = std::make_unique<NodalPhysicalMidi>(std::make_unique<System>(quiet));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto start = std::chrono::steady_clock::now();
    ports.reset();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(500));
  }
  std::puts("NODAL_MIDI_PORTS_PASS fake-only stableID hotplug failure independent-port cached-read wake-on-send prompt-stop");
}
