#include "nodal_rml_worker_adapter.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>

using namespace pulp_importer_rml;

struct ConsumerProbe {
  int writes = 0;
  int rebinds = 0;
  int browsers = 0;
};

static bool probe_write(void* raw, uint8_t, uint16_t, float, GesturePhase) noexcept {
  ++static_cast<ConsumerProbe*>(raw)->writes;
  return true;
}
static bool probe_rebind(void* raw, uint8_t) noexcept {
  ++static_cast<ConsumerProbe*>(raw)->rebinds;
  return true;
}
static bool probe_browser(void* raw, BrowserActionKind, uint8_t, uint32_t) noexcept {
  ++static_cast<ConsumerProbe*>(raw)->browsers;
  return true;
}


int main() {
  WorkerCommandSink<4> sink;
  WorkerCommand command;

  assert(sink.queue_parameter_write(2, 137, 0.75f, GesturePhase::Begin));
  assert(sink.queue_lfo2_dest(2, 8));
  assert(!sink.queue_lfo2_dest(2, 9));
  assert(sink.queue_part_rebind(3));
  assert(sink.queue_browser_action(BrowserActionKind::SelectRow, 3, 42));
  assert(!sink.queue_browser_action(BrowserActionKind::Next, 3));
  assert(sink.size() == 4);
  assert(!sink.queue_browser_action(BrowserActionKind::Previous, 3));

  assert(sink.try_pop(command));
  assert(command.kind == WorkerCommandKind::ParameterWrite && command.part == 2 &&
         command.parameter_id == 137 && command.value == 0.75f &&
         command.gesture == GesturePhase::Begin);
  assert(sink.try_pop(command));
  assert(command.kind == WorkerCommandKind::ParameterWrite && command.part == 2 &&
         command.parameter_id == WorkerCommandSink<4>::kLfo2DestParameterId &&
         command.value == 8.0f && command.gesture == GesturePhase::Update);
  assert(sink.queue_browser_action(BrowserActionKind::Next, 3));
  assert(sink.try_pop(command));
  assert(command.kind == WorkerCommandKind::RebindPart && command.part == 3);
  assert(sink.try_pop(command));
  assert(command.kind == WorkerCommandKind::BrowserAction &&
         command.browser_action == BrowserActionKind::SelectRow &&
         command.row == 42);
  assert(sink.try_pop(command));
  assert(command.browser_action == BrowserActionKind::Next && command.row == 0);
  assert(!sink.try_pop(command));

  assert(!sink.queue_parameter_write(16, 137, 0.5f));
  assert(sink.queue_part_rebind(15));
  assert(!sink.queue_part_rebind(16));
  assert(!sink.queue_parameter_write(1, 0, 0.5f));
  assert(!sink.queue_parameter_write(1, 137, NAN));
  assert(!sink.queue_parameter_write(1, 137, 0.5f, static_cast<GesturePhase>(99)));
  assert(!sink.queue_browser_action(BrowserActionKind::Next, 1, 9));
  assert(!sink.queue_browser_action(BrowserActionKind::SelectRow, 16, 1));
  assert(!sink.queue_browser_action(static_cast<BrowserActionKind>(99), 1));
  ConsumerProbe probe;
  WorkerCommandCallbacks callbacks{&probe, probe_write, probe_rebind, probe_browser};
  WorkerCommandSink<8> product_sink;
  assert(product_sink.queue_parameter_write(0, 11, 0.25f));
  assert(product_sink.queue_part_rebind(3));
  assert(product_sink.queue_browser_action(BrowserActionKind::Next, 1));
  assert(product_sink.queue_part_rebind(15));
  const auto drained = NodalWorkerCommandConsumer{}.drain(product_sink, callbacks);
  assert(drained.applied == 3 && drained.rejected == 1);
  assert(probe.writes == 1 && probe.rebinds == 1 && probe.browsers == 1);
  return 0;
}
