#include "nodal_applied_state.hpp"
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "applied-state failure %d: %s\n", __LINE__, #x); return 1; } } while (false)
using namespace pulp_importer_native_nodal;

int main() {
  pulp::state::StateStore store;
  store.add_parameter({.id=100, .name="applied", .range={0,127,0}});
  NodalAppliedState ledger(7);
  auto value=nodal_read_identified_value(store,100);
  CHECK(value.baseline && value.value==0);
  ledger.record(*value.baseline,0,7);
  CHECK(ledger.current(store,100,0,7));
  CHECK(!ledger.current(store,100,1,7));
  CHECK(!ledger.current(store,100,0,8));
  CHECK(!ledger.current(store,256,0,7));
  CHECK(!ledger.current(store,100,5,7));
  // A same-value edit before the listener runs changes exact authority even
  // though no revision-ledger notification has been observed here.
  store.set_value_rt(100,0);
  CHECK(!ledger.current(store,100,0,7));
  ledger.record(*store.capture_feedback_baseline(100),0,7);
  store.set_value_rt(100,1);
  store.set_value_rt(100,0);
  CHECK(!ledger.current(store,100,0,7));
  const auto baseline=store.capture_feedback_baseline(100);
  const auto result=store.set_value_rt_if_baseline(*baseline,42);
  ledger.record_publication(store,100,result,0,7);
  CHECK(ledger.current(store,100,0,7));
  store.set_value_rt(100,42);
  // A newer publication between successful CAS and token recapture is not
  // adopted, including an explicit publication of the identical value.
  ledger.record_publication(store,100,result,0,7);
  CHECK(!ledger.current(store,100,0,7));
  ledger.record(*store.capture_feedback_baseline(100),0,6);
  CHECK(!ledger.current(store,100,0,7));
  ledger.record(*store.capture_feedback_baseline(100),0,7);
  const auto saved=store.serialize();
  CHECK(store.deserialize(saved));
  CHECK(!ledger.current(store,100,0,7));
  ledger.record(*store.capture_feedback_baseline(100),0,7);
  ledger.reset(8);
  CHECK(!ledger.current(store,100,0,8));
  std::puts("NODAL_APPLIED_STATE_PASS same-value ABA publication-race silent-restore domain generation bounds");
}
