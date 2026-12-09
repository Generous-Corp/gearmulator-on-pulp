// A queue made before the host lends its run loop (a processor is made before the editor's view gets its frame) keeps what
// is posted to it, from any thread, and runs it once an editor attaches and the loop is lent. Needs a Pulp with
// register_host_run_loop (Linux: the host's UI loop); a fake loop stands in for the host here. The control lends the loop and
// runs it before the rebind: nothing may run.

#include "jucePluginLib/mainThread.h"

#include <pulp/platform/main_thread.hpp>

#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <thread>

namespace pluginLib { void rebindMainThreadQueues(); }

namespace
{
	int g_failures = 0;
#define CHECK(_cond) do { if(!(_cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #_cond); ++g_failures; } } while(0)

	// a host UI loop driven by the test: timers fire when run() is called
	class FakeLoop final : public pulp::platform::HostRunLoop
	{
	public:
		bool on_ui_thread() const override { return std::this_thread::get_id() == m_ui; }
		std::uint64_t add_timer(std::chrono::milliseconds, std::function<void()> _tick) override { m_timers[++m_id] = std::move(_tick); return m_id; }
		void remove_timer(std::uint64_t _id) override { m_timers.erase(_id); }
		void run(const int _rounds) { for(int i = 0; i < _rounds; ++i) { auto copy = m_timers; for(auto& t : copy) if(m_timers.count(t.first)) t.second(); std::this_thread::sleep_for(std::chrono::milliseconds(3)); } }
		std::thread::id m_ui = std::this_thread::get_id();
	private:
		std::uint64_t m_id = 0;
		std::map<std::uint64_t, std::function<void()>> m_timers;
	};
}

int main()
{
	FakeLoop loop;
	pluginLib::MainThreadQueue queue;			// made with no loop lent, as a processor is
	int ran = 0, delayedRan = 0;
	std::thread t([&] { queue.post([&] { ++ran; }); queue.post([&] { ++ran; }); });
	t.join();
	queue.postDelayed(5, [&] { ++delayedRan; });

	CHECK(!pulp::platform::main_thread_supported());
	CHECK(ran == 0);

	const auto token = pulp::platform::register_host_run_loop(loop);		// the view's setFrame
	// control (the behaviour before the rebind existed): with the loop lent but no editor attached nothing runs
	loop.run(20);
	CHECK(ran == 0);
	CHECK(delayedRan == 0);
	pluginLib::rebindMainThreadQueues();										// the editor attaches
	loop.run(40);
	CHECK(ran == 2);
	CHECK(delayedRan == 1);

	// after the rebind, posts from any thread run through the loop
	std::thread t2([&] { queue.post([&] { ++ran; }); });
	t2.join();
	loop.run(10);
	CHECK(ran == 3);

	pulp::platform::unregister_host_run_loop(token);
	if(g_failures)
	{
		std::printf("%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("main thread rebind tests passed\n");
	return 0;
}
