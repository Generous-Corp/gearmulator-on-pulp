#include "nodal_focus_bindings.hpp"
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>
#if __APPLE__
#include <pulp/format/au_v2_common.hpp>
#endif
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"focus failure %d: %s\n",__LINE__,#x); return 1; } } while(false)
using namespace pulp_importer_native_nodal;
int main() {
  using Origin = NodalFocusOrigin;
  using Decision = NodalFocusPriority::Decision;
  NodalFocusPriority priority;
  CHECK(priority.accept(Origin::Preset, 1) == Decision::Ignore);
  CHECK(priority.accept(Origin::Derived, 1) == Decision::Ignore);
  CHECK(priority.accept(Origin::Unknown, 1) == Decision::Select);
  CHECK(priority.accept(Origin::Host, 2) == Decision::Select);
  CHECK(priority.accept(Origin::Midi, 3) == Decision::Restart);
  CHECK(priority.accept(Origin::Unknown, 2) == Decision::Ignore);
  CHECK(priority.accept(Origin::Ui, 4) == Decision::Select);
  CHECK(priority.accept(Origin::Host, 2) == Decision::Ignore);
  CHECK(priority.accept(Origin::Ui, 5) == Decision::Select);
  priority.clear();
  CHECK(priority.accept(Origin::Midi, 3) == Decision::Select);
  NodalFocusQueue<4> tiny;
  for (int i=0;i<4;++i) CHECK(tiny.push({1,0,0,Origin::Host,i}));
  CHECK(!tiny.push({})); CHECK(tiny.dropped()==1);
  for (int i=0;i<4;++i) CHECK(tiny.pop()->value==i);
  CHECK(!tiny.pop());
  CHECK(tiny.push({1,0,0,Origin::Host,5})); CHECK(tiny.pop()->value==5);
  NodalFocusQueue<> queue;
  std::atomic<unsigned> done{0};
  std::atomic<uint64_t> accepted{0};
  std::vector<std::thread> producers;
  for (unsigned p=0;p<4;++p) producers.emplace_back([&,p] {
    for (int i=0;i<20000;++i) if(queue.push({1,static_cast<uint16_t>(p),0,Origin::Host,i})) ++accepted;
    ++done;
  });
  std::array<int,4> last{-1,-1,-1,-1}; uint64_t consumed=0;
  while(done.load()!=4) {
    if(auto event=queue.pop()) { CHECK(event->value>last[event->parameter]); last[event->parameter]=event->value; ++consumed; }
    else std::this_thread::yield();
  }
  for(auto& thread:producers) thread.join();
  while(auto event=queue.pop()) { CHECK(event->value>last[event->parameter]); last[event->parameter]=event->value; ++consumed; }
  CHECK(consumed==accepted); CHECK(accepted+queue.dropped()==80000);
  auto transport=std::make_shared<NodalFocusTransport>();
  CHECK(!transport->publish(1,1,0,Origin::Host));
  const auto epoch=transport->begin();
  CHECK(transport->publish(1,1,0,Origin::Host));
  transport->end(); CHECK(!transport->publish(1,1,0,Origin::Ui));
  CHECK(transport->begin()!=epoch); CHECK(transport->queue.pop()->epoch==epoch);
  auto bindings=std::make_shared<const NodalFocusBindings>();
  CHECK(bindings->host[100+1]==nodal_focus_parameter("Lfo1Rate"));
  bindings->publish_midi(*transport,35,3,0);
  CHECK(transport->queue.pop()->parameter==nodal_focus_parameter("Sync"));
  CHECK(transport->queue.pop()->parameter==nodal_focus_parameter("RingMod"));
#if __APPLE__
  // Exercise the SDK's actual explicit AU scope, not a thread heuristic.
  pulp::state::StateStore store;
  store.add_parameter({.id=101,.name="Lfo1Rate",.range={0,127,0}});
  auto token=nodal_focus_host_listener(store,transport,bindings,&pulp::format::au::host_is_writing_param,[]{return uint8_t{0};});
  store.set_value(101,10); CHECK(!transport->queue.pop()); // UI/derived unscoped write
  { pulp::format::au::ScopedHostParamWrite scope; store.set_value_rt(101,20); }
  const auto host=transport->queue.pop(); CHECK(host && host->origin==Origin::Host && host->value==20);
  token.reset();
  { pulp::format::au::ScopedHostParamWrite scope; store.set_value_rt(101,30); }
  CHECK(!transport->queue.pop());
#endif
  std::puts("NODAL_FOCUS_ACTIVITY_PASS priority bounded-MPSC overflow epoch MIDI AU-scope");
}
