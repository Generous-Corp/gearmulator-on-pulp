#include "nodal_physical_sysex_input.hpp"
#include "nodal_sysex_ingress.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>

using namespace pulp_importer_native_nodal;
using Mailbox = NodalPhysicalSysex;
namespace {
thread_local bool forbid_heap = false;
thread_local unsigned heap_operations = 0;
}
void* operator new(std::size_t size) {
  if (forbid_heap) ++heap_operations;
  if (auto* value = std::malloc(size ? size : 1)) return value;
  throw std::bad_alloc();
}
void operator delete(void* value) noexcept {
  if (value && forbid_heap) ++heap_operations;
  std::free(value);
}
void operator delete(void* value, std::size_t) noexcept { ::operator delete(value); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* value) noexcept { ::operator delete(value); }
void operator delete[](void* value, std::size_t) noexcept { ::operator delete(value); }
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "PHYSICAL_SYSEX_FAIL %d: %s\n", __LINE__, #x); return 1; } } while(false)

struct Capture {
  std::array<std::array<uint8_t, Mailbox::kMaxBytes>, Mailbox::kCapacity> bytes{};
  std::array<std::size_t, Mailbox::kCapacity> sizes{};
  std::array<double, Mailbox::kCapacity> times{};
  unsigned count = 0;
  bool operator()(Mailbox::PacketView packet) noexcept {
    if (packet.origin != Mailbox::Origin::Physical || count == bytes.size()) return false;
    std::copy(packet.bytes.begin(), packet.bytes.end(), bytes[count].begin());
    sizes[count] = packet.bytes.size(); times[count] = packet.timestamp; ++count;
    return true;
  }
};
struct Input final : pulp::midi::MidiInput {
  pulp::midi::MidiSysexCallback sysex;
  bool opened = false, registered_before_open = false;
  void set_sysex_callback(pulp::midi::MidiSysexCallback cb) override { sysex = std::move(cb); }
  bool open(const std::string&, pulp::midi::MidiInputCallback) override {
    registered_before_open = bool(sysex); return opened = true;
  }
  void close() override { opened = false; }
  bool is_open() const override { return opened; }
};
std::vector<uint8_t> payload(std::size_t size, uint8_t value = 42) {
  std::vector<uint8_t> result(size, value);
  result.front() = 0xf0; result.back() = 0xf7; return result;
}

int main() {
  auto mailbox = std::make_shared<Mailbox>();
  auto connection = mailbox->next_connection();
  Input input;
  CHECK(!bind_physical_sysex_input(input, {}, connection));
  CHECK(!bind_physical_sysex_input(input, mailbox, 0));
  CHECK(bind_physical_sysex_input(input, mailbox, connection));
  CHECK(input.open("fake-input", {}));
  CHECK(input.registered_before_open);
  auto single = payload(149), multi = payload(725);
  forbid_heap = true;
  input.sysex(single, 1.25); input.sysex(multi, 2.5);
  forbid_heap = false;
  CHECK(heap_operations == 0);
  single[10] = 1; multi[10] = 2; // The borrowed source has already changed.
  Capture capture;
  forbid_heap = true;
  mailbox->drain(capture);
  forbid_heap = false;
  CHECK(heap_operations == 0);
  CHECK(capture.count == 2 && capture.sizes[0] == 149 && capture.sizes[1] == 725);
  CHECK(capture.bytes[0][10] == 42 && capture.bytes[1][10] == 42);
  CHECK(capture.times[0] == 1.25 && capture.times[1] == 2.5);

  for (const auto& invalid : {std::vector<uint8_t>{}, std::vector<uint8_t>{0xf0},
        std::vector<uint8_t>{1, 2}, std::vector<uint8_t>{0xf0, 0x90, 0xf7}, payload(1025)})
    input.sysex(invalid, 0);
  capture.count = 0; mailbox->drain(capture);
  CHECK(capture.count == 0 && mailbox->counters().invalid == 5);
  const auto maximum = payload(1024);
  input.sysex(maximum, 0); mailbox->drain(capture);
  CHECK(capture.count == 1 && capture.sizes[0] == 1024);

  // Exact product conversion preserves host versus hardware provenance.
  NodalSysexIngress ingress;
  CHECK(ingress.source == synthLib::MidiEventSource::Host);
  CHECK(ingress.copy_physical({Mailbox::Origin::Physical, multi, 9.0}));
  auto device_event = ingress.materialize();
  CHECK(device_event.source == synthLib::MidiEventSource::Physical);
  CHECK(device_event.offset == 0 && device_event.sysex.size() == multi.size());
  CHECK(std::equal(device_event.sysex.begin(), device_event.sysex.end(), multi.begin()));
  CHECK(ingress.copy_physical({Mailbox::Origin::Physical, maximum, 0}));
  CHECK(!ingress.copy_physical({Mailbox::Origin::Physical, {}, 0}));
  const auto oversized = payload(1025);
  CHECK(!ingress.copy_physical({Mailbox::Origin::Physical, oversized, 0}));
  forbid_heap = true;
  const bool copied_host = ingress.copy_host(single, 17);
  forbid_heap = false;
  CHECK(copied_host && heap_operations == 0);
  CHECK(ingress.materialize().source == synthLib::MidiEventSource::Host);
  CHECK(ingress.materialize().offset == 17);

  // Fixed capacity: no truncation and no overwrite of unread packets.
  for (unsigned i = 0; i != Mailbox::kCapacity + 1; ++i) input.sysex(multi, i);
  CHECK(mailbox->counters().full == 1);
  capture.count = 0; mailbox->drain(capture);
  CHECK(capture.count == Mailbox::kCapacity && capture.times[15] == 15);
  for (int i = 0; i != 100; ++i) { // Ring index wrap with no loss.
    input.sysex(multi, i); capture.count = 0; mailbox->drain(capture);
    CHECK(capture.count == 1 && capture.times[0] == i);
  }
  input.sysex(multi, 0);
  mailbox->drain([](Mailbox::PacketView) noexcept { return false; });
  CHECK(mailbox->counters().destination == 1);

  // Invalidate queued bytes and callbacks before closing/replacing an input.
  input.sysex(single, 0);
  auto retained_callback = input.sysex;
  connection = mailbox->next_connection(); input.close();
  retained_callback(single, 0);
  capture.count = 0; mailbox->drain(capture);
  CHECK(capture.count == 0 && mailbox->counters().stale == 2);
  bind_physical_sysex_input(input, mailbox, connection); input.open("new-input", {});
  input.sysex(single, 3.5); mailbox->drain(capture);
  CHECK(capture.count == 1 && capture.times[0] == 3.5);
  std::weak_ptr<Mailbox> weak = mailbox;
  mailbox->next_connection(); input.close(); input.sysex = {};
  mailbox.reset(); // A late backend callback owns only the safe mailbox.
  CHECK(!weak.expired()); retained_callback(single, 0);
  CHECK(weak.lock()->counters().stale == 3);
  retained_callback = {}; CHECK(weak.expired());

  // Potential concurrent OS producers never race packet bytes. The consumer
  // is a single audio-like thread; producer contention is an explicit drop.
  Mailbox concurrent;
  const auto token = concurrent.next_connection();
  std::atomic<unsigned> finished{0};
  auto produce = [&](uint8_t value) {
    const auto message = payload(725, value);
    for (int i = 0; i != 20000; ++i) concurrent.receive(token, message, value);
    finished.fetch_add(1, std::memory_order_release);
  };
  std::thread first(produce, 1), second(produce, 2);
  uint64_t delivered = 0;
  bool torn = false;
  auto consume = [&](Mailbox::PacketView packet) noexcept {
    ++delivered;
    const auto expected = static_cast<uint8_t>(packet.timestamp);
    torn |= packet.origin != Mailbox::Origin::Physical || packet.bytes.size() != 725 ||
            packet.bytes.front() != 0xf0 || packet.bytes.back() != 0xf7 ||
            !std::all_of(packet.bytes.begin() + 1, packet.bytes.end() - 1,
                         [expected](uint8_t byte) { return byte == expected; });
    return true;
  };
  while (finished.load(std::memory_order_acquire) != 2) concurrent.drain(consume);
  first.join(); second.join(); concurrent.drain(consume);
  const auto counts = concurrent.counters();
  CHECK(!torn && counts.invalid == 0 && counts.stale == 0 && counts.destination == 0);
  CHECK(delivered + counts.full + counts.contention == 40000);
  std::puts("NODAL_PHYSICAL_SYSEX_PASS fake-input bounded-copy Physical-tag RT-no-heap stale-lifetime concurrent-producer");
}
