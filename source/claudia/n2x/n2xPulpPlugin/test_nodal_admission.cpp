#include "nodal_admission.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using Transaction = nodal::admission::Transaction;
void require(bool value, const char* name) {
  if (!value) {
    std::fprintf(stderr, "admission FAIL: %s\n", name);
    std::exit(1);
  }
}
struct Delivery {
  uint64_t request;
  uint8_t part;
  bool program;
};
// Deterministic boundary double: mirrors the worker's all-or-nothing slot
// reservation, then short-input/control prefix, then remaining host SysEx.
// Production Transaction owns staging and settlement; the sink only reports
// capacity and records admitted effects. This is not a real AU saturation test.
struct Sink {
  bool free_slot = true;
  std::size_t short_input = 0, host_sysex = 0;
  unsigned panic = 0, hold = 0;
  std::vector<Delivery> patches;
  std::vector<Delivery> arrows;

  void submit(Transaction& tx) {
    std::size_t controls = 0;
    const auto bits = tx.actions.pending;
    const auto panic_index = controls;
    if (bits & Transaction::panic) tx.control_index(8, controls++);
    const auto hold_index = controls;
    if (bits & Transaction::hold) tx.control_index(0, controls++);
    const auto available = 128 - std::min<std::size_t>(128, short_input);
    const auto admitted = free_slot ? std::min(controls, available) : 0;
    if (free_slot) {
      if ((bits & Transaction::panic) && panic_index < admitted) ++panic;
      if ((bits & Transaction::hold) && hold_index < admitted) ++hold;
      for (const auto bit : {3u, 4u})
        if (bits & (1u << bit))
          arrows.push_back({1u << bit, tx.actions.destination_part[bit],
                            tx.actions.destination_program_mode[bit]});
      if (tx.patch.staged)
        patches.push_back({tx.patch.staged, tx.patch.staged_part,
                           tx.patch.staged_program_mode});
      const auto admitted_sysex = std::min(host_sysex, available - admitted);
      require(std::min<std::size_t>(128, short_input) + admitted + admitted_sysex <= 128,
              "combined MIDI bound");
    }
    tx.settle(free_slot, admitted);
  }
};

void refused_retry_and_partial_prefix() {
  Transaction tx;
  std::atomic<uint32_t> ui{Transaction::panic | Transaction::hold};
  Sink sink;
  sink.free_slot = false;
  tx.begin(ui, 11, 0, true, false);
  sink.submit(tx);
  require(tx.patch.staged == 11 && tx.patch.committed == 0, "refused patch retained");
  require(tx.actions.pending == (Transaction::panic | Transaction::hold), "refused actions retained");
  require(sink.patches.empty() && sink.panic == 0 && sink.hold == 0, "no refused side effects");

  // Selected part and live mode change, but the same request retains its first
  // staging destination and token mode. Host MIDI leaves one control slot.
  tx.begin(ui, 11, 3, true, true);
  sink.free_slot = true;
  sink.short_input = 127;
  sink.host_sysex = 32;
  sink.submit(tx);
  require(sink.patches.size() == 1 && sink.patches[0].part == 0 && !sink.patches[0].program,
          "retained patch destination and packed mode");
  require(sink.panic == 1 && sink.hold == 0, "partial prefix delivers panic only");
  require(tx.actions.pending == Transaction::hold, "hold remains pending after successful partial block");
  tx.begin(ui, 11, 3, true, true);
  sink.short_input = 0;
  sink.submit(tx);
  require(sink.panic == 1 && sink.hold == 1 && sink.patches.size() == 1, "retry without duplicates");
  tx.begin(ui, 11, 3, true, true);
  sink.submit(tx);
  require(sink.panic == 1 && sink.hold == 1 && sink.patches.size() == 1, "settled callback stays empty");
}

void late_producer_and_latest_request() {
  Transaction tx;
  std::atomic<uint32_t> ui{Transaction::panic};
  std::atomic<uint64_t> requests{21};
  Sink sink;
  tx.begin(ui, requests.load(), 0, true, true);
  // Exactly between mailbox exchange and settlement. Even the same bit must
  // survive because this click arrived after the old transaction was staged.
  ui.fetch_or(Transaction::panic | Transaction::hold);
  requests.store(22);
  sink.submit(tx);
  require(ui.load() == (Transaction::panic | Transaction::hold), "settlement never exchanges producer mailbox");
  require(tx.patch.committed == 21 && requests.load() == 22, "new request survives admitted A");
  tx.begin(ui, requests.load(), 1, false, false);
  sink.submit(tx);
  require(sink.panic == 2 && sink.hold == 1 && sink.patches.size() == 2, "late producer delivered next block");
  require(sink.patches[1].request == 22 && sink.patches[1].part == 1, "B follows admitted A");

  // A newer Browser request supersedes an unadmitted older request.
  sink.free_slot = false;
  tx.begin(ui, 23, 0, true, true);
  sink.submit(tx);
  tx.begin(ui, 24, 2, false, false);
  sink.free_slot = true;
  sink.submit(tx);
  require(sink.patches.size() == 3 && sink.patches.back().request == 24,
          "latest B replaces refused A");
}

void arrows_and_lifecycle() {
  Transaction tx;
  std::atomic<uint32_t> ui{Transaction::previous};
  Sink sink;
  sink.free_slot = false;
  tx.begin(ui, 0, 0, true, true);
  sink.submit(tx);
  ui.fetch_or(Transaction::previous | Transaction::next);
  tx.begin(ui, 0, 1, false, true);
  sink.free_slot = true;
  sink.submit(tx);
  require(sink.arrows.size() == 2, "same pending bit coalesces");
  require(sink.arrows[0].part == 0 && sink.arrows[0].program, "previous retains A");
  require(sink.arrows[1].part == 1 && !sink.arrows[1].program, "next retains B");

  ui.store(Transaction::hold | Transaction::next);
  tx.begin(ui, 31, 2, true, true);
  sink.free_slot = false;
  sink.submit(tx);
  ui.store(Transaction::panic);
  tx.reset(ui, 31); // processor is suspended during restore/release
  require(ui.load() == 0 && tx.actions.pending == 0 && tx.patch.staged == 0,
          "lifecycle invalidates staged and mailbox intents");
  tx.begin(ui, 31, 3, false, false);
  sink.free_slot = true;
  sink.submit(tx);
  require(sink.patches.empty() && sink.arrows.size() == 2 && sink.hold == 0 && sink.panic == 0,
          "pre-restore intent cannot replay");
  tx.begin(ui, 32, 3, false, false);
  sink.short_input = 128;
  ui.store(Transaction::hold);
  sink.submit(tx);
  require(sink.patches.size() == 1 && sink.patches[0].request == 32,
          "patch admits independently of saturated MIDI");
  tx.begin(ui, 32, 3, false, false);
  sink.submit(tx);
  require(tx.actions.pending == Transaction::hold && sink.hold == 0,
          "zero-prefix action retained on successful slot");
  sink.short_input = 0;
  tx.begin(ui, 32, 3, false, false);
  sink.submit(tx);
  require(sink.hold == 1 && sink.patches.size() == 1, "zero-prefix retry has no duplicate patch");
}
} // namespace

int main() {
  refused_retry_and_partial_prefix();
  late_producer_and_latest_request();
  arrows_and_lifecycle();
  std::puts("admission PASS: refused/partial/late/latest/destination/reset transactions");
}
