#include "rml_native_host_contract.hpp"
#include <cassert>
using namespace pulp_importer_rml;
static bool yes(void*) noexcept { return true; }
static bool write(void*, uint8_t, int, uint8_t) noexcept { return true; }
static bool status(void*, std::string_view) noexcept { return true; }
int main() {
  NativeHostCallbacks callbacks;
  assert(!callbacks.ready());
  int context = 0;
  callbacks = {&context, yes, yes, write, status, yes, yes};
  assert(callbacks.ready());
  callbacks.has_host_receipts = nullptr;
  assert(!callbacks.ready());
  return 0;
}
