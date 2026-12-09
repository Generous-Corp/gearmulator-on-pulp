// The carry that holds a dropped block's MIDI for the next submitted block:
// order, capacity, and release-priority on overflow.

#include "nodal_midi_carry.hpp"

#include <cstdio>

using namespace pulp_importer_native_nodal;

#define CHECK(x)                                                         \
  do {                                                                   \
    if (!(x)) {                                                          \
      std::fprintf(stderr, "midi carry failure %d: %s\n", __LINE__, #x); \
      return 1;                                                          \
    }                                                                    \
  } while (0)

int main() {
  {
    // Order is kept; clear() empties it.
    NodalMidiCarry<4> carry;
    carry.push({0x90, 60, 100, 0});
    carry.push({0xb0, 7, 20, 1});
    carry.push({0x80, 60, 0, 0});
    CHECK(carry.events().size() == 3);
    CHECK(carry.events()[0].status == 0x90 && carry.events()[1].data1 == 7 && carry.events()[1].origin == 1);
    CHECK(carry.events()[2].status == 0x80);
    CHECK(carry.dropped() == 0);
    carry.clear();
    CHECK(carry.events().empty());
  }
  {
    // Full: an ordinary event is dropped, a note-off displaces the newest
    // event that does not release voices, keeping the rest in order.
    NodalMidiCarry<3> carry;
    carry.push({0x90, 60, 100, 0});
    carry.push({0x90, 64, 100, 0});
    carry.push({0xb0, 1, 5, 0});
    carry.push({0x90, 67, 100, 0});  // dropped
    CHECK(carry.dropped() == 1);
    CHECK(carry.events()[2].status == 0xb0);
    carry.push({0x80, 60, 0, 0});    // displaces the CC (newest non-release)
    CHECK(carry.dropped() == 2);
    CHECK(carry.events()[0].data1 == 60 && carry.events()[1].data1 == 64);
    CHECK(carry.events()[2].status == 0x80 && carry.events()[2].data1 == 60);
    carry.push({0x90, 64, 0, 0});    // velocity-0 note-on releases too
    carry.push({0xb3, 123, 0, 0});   // all notes off
    CHECK(carry.events().size() == 3);
    CHECK(carry.events()[0].status == 0x80 && carry.events()[1].data2 == 0 && carry.events()[2].data1 == 123);
    carry.push({0x80, 72, 0, 0});    // all slots release voices: this one is lost
    CHECK(carry.dropped() == 5);
    CHECK(carry.events()[2].data1 == 123);
  }
  std::puts("NODAL_MIDI_CARRY_PASS order overflow release-priority");
  return 0;
}
