#include "nodal_bootstrap_state.hpp"
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "bootstrap failure %d: %s\n", __LINE__, #x); return 1; } } while (false)
using namespace pulp_importer_native_nodal;

int main() {
  pulp::state::StateStore store;
  for (auto id : {100u, 101u, 102u, 103u, 104u, 255u, 256u})
    store.add_parameter({.id=id, .name="bootstrap", .range={0,127,0}});
  NodalBootstrapState baseline;
  for (auto id : {100u, 101u, 102u, 103u, 255u, 256u}) baseline.capture(store,id);
  CHECK(baseline.hydrate(store,100,42));
  CHECK(store.get_value(100)==42);
  CHECK(!baseline.hydrate(store,100,17));
  CHECK(store.get_value(100)==42);
  // Explicit equal-value writes are intent, not untouched defaults.
  store.set_value_rt(101,0);
  CHECK(!baseline.hydrate(store,101,42));
  CHECK(store.get_value(101)==0);
  // Returning to the old value must not resurrect its publication identity.
  store.set_value(102,10);
  store.set_value(102,0);
  CHECK(!baseline.hydrate(store,102,42));
  CHECK(!baseline.hydrate(store,104,42));
  CHECK(baseline.hydrate(store,255,42));
  CHECK(!baseline.hydrate(store,256,42));
  CHECK(store.get_value(256)==0);
  // Even a listener-silent restore of identical values invalidates baselines.
  const auto saved=store.serialize();
  CHECK(store.deserialize(saved));
  CHECK(!baseline.hydrate(store,103,42));
  CHECK(store.get_value(103)==0);
  std::puts("NODAL_BOOTSTRAP_STATE_PASS untouched same-value ABA silent-restore bounds");
}
