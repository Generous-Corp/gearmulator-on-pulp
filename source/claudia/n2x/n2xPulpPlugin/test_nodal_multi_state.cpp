#include "nodal_multi_state.hpp"
#include <array>
#include <cstdio>
#include <vector>
using namespace pulp_importer_native_nodal;
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "multi-state failure line%d\n", __LINE__);          \
      return 1;                                                                \
    }                                                                          \
  } while (false)
int main() {
  std::vector<uint8_t> unnamed(n2x::g_multiDumpSize, 7);
  unnamed.back() = 0xf7;
  auto multi = nodal_copy_multi_state(unnamed);
  CHECK(multi);
  CHECK((*multi)[n2x::g_multiDumpSize - 1] == 0xf7);
  CHECK((*multi)[n2x::g_multiDumpSize] == 0);
  (*multi)[10] = 3;
  CHECK(nodal_write_multi_state(unnamed, *multi));
  CHECK(unnamed.size() == n2x::g_multiDumpSize && unnamed[10] == 3);
  auto unnamed_joined = unnamed;
  unnamed_joined.insert(unnamed_joined.end(), 20, 0x5a);
  const auto unnamed_copy = nodal_copy_multi_state(unnamed_joined);
  CHECK(unnamed_copy && (*unnamed_copy)[n2x::g_multiDumpSize] == 0);
  CHECK(nodal_write_multi_state(unnamed_joined, *unnamed_copy));
  for (std::size_t i = unnamed.size(); i < unnamed_joined.size(); ++i)
    CHECK(unnamed_joined[i] == 0x5a);
  auto named = std::vector<uint8_t>(multi->size(), 9);
  CHECK(nodal_copy_multi_state(named)->back() == 9);
  auto joined = named;
  joined.insert(joined.end(), 20, 0x5a);
  const auto copied = nodal_copy_multi_state(joined);
  CHECK(copied && copied->back() == 9);
  CHECK(nodal_write_multi_state(joined, *copied));
  for (std::size_t i = named.size(); i < joined.size(); ++i)
    CHECK(joined[i] == 0x5a);
  unnamed.pop_back();
  CHECK(!nodal_copy_multi_state(unnamed));
  CHECK(!nodal_write_multi_state(unnamed, *multi));
  std::puts("NODAL_MULTI_STATE_PASS unnamed named short trailing");
}
