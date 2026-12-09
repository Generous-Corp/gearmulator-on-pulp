#include "nodal_default_patch_name.hpp"

#include "nodal_test_require.hpp"
#include <cstdio>

using namespace pulp_importer_native_nodal;

int main() {
  // Idle edit buffer: the original LCD reads e.00 (rendered E.00 by the font).
  NODAL_REQUIRE(nodal_default_patch_name(true, true, 0, 0) == "e.00");
  // Part B-D edit buffers carry their part number as the program.
  NODAL_REQUIRE(nodal_default_patch_name(true, true, 0, 1) == "e.01");
  NODAL_REQUIRE(nodal_default_patch_name(true, true, 0, 3) == "e.03");
  NODAL_REQUIRE(nodal_default_patch_name(true, false, 2, 7) == "2.07");
  NODAL_REQUIRE(nodal_default_patch_name(true, false, 0, 99) == "0.99");
  NODAL_REQUIRE(nodal_default_patch_name(false, true, 0, 0) == "e.A0");
  NODAL_REQUIRE(nodal_default_patch_name(false, false, 1, 34) == "1.D4");
  NODAL_REQUIRE(nodal_default_patch_name(false, false, 1, 99) == "1.L9");
  // A prefix index past the table wraps like the source's modulo.
  NODAL_REQUIRE(nodal_default_patch_name(false, false, 0, 100) == "0.A0");
  std::puts("NODAL_DEFAULT_PATCH_NAME_PASS");
}
