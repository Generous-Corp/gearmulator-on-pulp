#include "nodal_feedback_queue.hpp"
#include <cstdint>
#include <iostream>
struct S { std::uint64_t sequence = 0; };
int main() {
  pulp_importer_native_nodal::NodalFeedbackQueue<S, 16> q; S out{};
  for (std::uint64_t i=1;i<=16;++i) if(!q.try_push({i})) return 1;
  if(q.try_push({17})) return 2;
  for (std::uint64_t i=1;i<=16;++i) if(!q.try_pop(out)||out.sequence!=i) return 3;
  if(q.try_pop(out)) return 4; if(!q.try_push({17})) return 5;
  if(!q.try_pop(out)||out.sequence!=17) return 6;
  for(int round=0;round<100;++round){ q.reset(); if(!q.try_push({static_cast<std::uint64_t>(round)})) return 7; if(!q.try_pop(out)||out.sequence!=static_cast<std::uint64_t>(round)) return 8; }
  q.reset(); if(q.try_pop(out)) return 9;
  std::cout << "native Nodal feedback queue: PASS\n"; return 0;
}
