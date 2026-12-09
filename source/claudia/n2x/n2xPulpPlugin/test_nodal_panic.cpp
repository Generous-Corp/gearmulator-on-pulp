// NodalPanicScheduler: the original's two panic buttons produce exactly its
// events, at its timing, whatever the block size.

#include "nodal_panic.hpp"

#include <cstdio>
#include <map>
#include <tuple>
#include <vector>

using namespace pulp_importer_native_nodal;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "panic failure %d: %s\n", __LINE__, #x);             \
      return 1;                                                                \
    }                                                                          \
  } while (false)

namespace {
struct Timed { uint64_t time; NodalPanicEvent event; };
std::vector<Timed> run(NodalPanicScheduler& panic, std::vector<uint32_t> blocks, uint32_t* max_in_block = nullptr) {
  std::vector<Timed> out;
  uint64_t position = 0;
  for (const auto frames : blocks) {
    uint32_t count = 0;
    panic.drain(frames, [&](const NodalPanicEvent& event) {
      out.push_back({position + event.offset, event});
      ++count;
      if (event.offset >= frames) out.push_back({~0ull, event});  // marks an out-of-block offset
    });
    if (max_in_block && count > *max_in_block) *max_in_block = count;
    position += frames;
  }
  return out;
}
}  // namespace

int main() {
  {
    NodalPanicScheduler panic;
    CHECK(run(panic, {512, 512}).empty());  // nothing until asked
    panic.request_all_notes_off();
    const auto out = run(panic, {512, 512});
    CHECK(out.size() == 16);
    for (uint8_t c = 0; c < 16; ++c) {
      CHECK(out[c].time == 0);
      CHECK(out[c].event.status == (0xB0 | c) && out[c].event.data1 == 123 && out[c].event.data2 == 0);
    }
  }
  {
    // 2048 note-offs, note n of every channel at n * 256, independent of the
    // block size, each delivered inside its block.
    const std::vector<std::vector<uint32_t>> layouts = {
        std::vector<uint32_t>(80, 512), std::vector<uint32_t>(300, 128),
        {37, 1000, 256, 255, 1, 4096, 4096, 4096, 4096, 4096, 4096, 4096, 4096, 4096}};
    for (const auto& layout : layouts) {
      NodalPanicScheduler panic;
      panic.request_note_off_every_note();
      uint32_t max_in_block = 0;
      const auto out = run(panic, layout, &max_in_block);
      CHECK(out.size() == 16 * 128);
      std::map<std::tuple<uint8_t, uint8_t>, uint64_t> seen;
      for (const auto& timed : out) {
        CHECK(timed.time != ~0ull);
        CHECK((timed.event.status & 0xF0) == 0x80 && timed.event.data2 == 64);
        CHECK(timed.time == uint64_t(timed.event.data1) * 256);
        CHECK(seen.emplace(std::tuple{timed.event.status, timed.event.data1}, timed.time).second);
      }
      CHECK(!panic.sweep_active());
      CHECK(max_in_block <= NodalPanicScheduler::max_events_per_block(4096));
    }
  }
  {
    // A repeated request restarts the sweep.
    NodalPanicScheduler panic;
    panic.request_note_off_every_note();
    run(panic, {1024});
    panic.request_note_off_every_note();
    const auto out = run(panic, std::vector<uint32_t>(70, 512));
    CHECK(out.size() == 16 * 128);
    CHECK(out.front().event.data1 == 0);
  }
  std::puts("NODAL_PANIC_PASS all-notes-off every-note-timing block-invariant restart");
  return 0;
}
