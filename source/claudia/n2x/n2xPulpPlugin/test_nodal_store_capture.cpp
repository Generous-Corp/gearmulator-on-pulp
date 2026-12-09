#include "nodal_store_capture.hpp"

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
  NodalStoreRevisionLedger ledger, peer;
  ledger.seed(100, 12);
  peer.seed(100, 20);
  require(ledger.revision(100) == 1 && ledger.acknowledged(100) == 1,
          "initial values are not pending edits");
  require(ledger.observed(100) == 12, "initial listener observation");
  // A host writer has exposed 103 but its synchronous notification has not
  // completed yet. Capture must reject until both revision and observation
  // have been published, rather than guessing from an old acknowledgment.
  require(ledger.observed(100) != 103, "writer-before-listener is detectable");
  ledger.mark(100);
  require(ledger.observed(100) != 103, "revision-before-observation is detectable");
  ledger.observe(100, 103);
  require(ledger.revision(100) == 2 && ledger.observed(100) == 103,
          "completed edit is observable");
  {
    NodalStoreRevisionLedger::InternalUpdate outer(ledger);
    ledger.mark(100);
    {
      NodalStoreRevisionLedger::InternalUpdate inner(ledger);
      ledger.mark(100);
    }
    ledger.mark(100);
    peer.mark(100);
    ledger.observe(100, 44);
    require(ledger.revision(100) == 2, "nested recall suppression survives inner exit");
    require(peer.revision(100) == 2, "suppression is instance specific");
    require(ledger.observed(100) == 44, "recall updates observation");
  }
  ledger.mark(100);
  require(ledger.revision(100) == 3, "external edit resumes after guard");
  ledger.acknowledge(100, 2);
  require(ledger.revision(100) > ledger.acknowledged(100),
          "older applied event cannot acknowledge later edit");
  ledger.acknowledge(100, 1);
  require(ledger.acknowledged(100) == 2, "out-of-order ack cannot regress");
  NodalStoreEventRevision control{100, 103, 3, 1};
  NodalStoreEventRevision performance{200, 7, 3};
  require(!control.admitted(0) && !control.admitted(1), "truncated control is not acknowledged");
  require(control.admitted(2), "admitted control has acknowledgment");
  require(performance.admitted(0), "separate performance event is admitted");
  // Simulate a full queue followed by a successful retry using the same
  // admission predicate used by the production worker slot.
  if (control.admitted(1)) ledger.acknowledge(control.id, control.revision);
  require(ledger.acknowledged(100) == 2, "full queue retains pending edit");
  if (control.admitted(2)) ledger.acknowledge(control.id, control.revision);
  require(ledger.acknowledged(100) == 3, "applied retry acknowledges edit");
  std::puts("native Nodal Store capture: PASS");
}
