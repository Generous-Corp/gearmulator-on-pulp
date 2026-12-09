// Tests pluginLib's main-thread seam on Pulp's main-thread layer. The process's
// main thread is the message thread; the run loop is spun here instead of by an app.

#include "jucePluginLib/mainThread.h"

#include <pulp/platform/main_thread.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <malloc/malloc.h>

#include <atomic>
#include <memory>
#include <string>
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <thread>
#include <vector>

namespace pluginLib { size_t mainThreadQueueRegistrySize(); }

namespace
{
	int g_failures = 0;

#define CHECK(_cond) do { if(!(_cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #_cond); ++g_failures; } } while(0)

	template<typename F> bool spinUntil(F _done, const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while(!_done() && CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
		return _done();
	}

	void spinFor(const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while(CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
	}

	struct CountingTimer final : pluginLib::MainThreadTimer
	{
		void timerCallback() override
		{
			++count;
			onMain = onMain && pluginLib::mainThread::isCurrentThread();
			if(stopAt && count == stopAt)
				stopTimer();
		}
		int count = 0;
		int stopAt = 0;
		bool onMain = true;
	};

	void testPost()
	{
		CHECK(pluginLib::mainThread::isCurrentThread());

		pluginLib::MainThreadQueue queue;
		std::atomic<bool> bgIsMain{true};
		std::vector<int> order;
		std::atomic<bool> mainSeen{true};

		std::thread t([&]
		{
			bgIsMain = pluginLib::mainThread::isCurrentThread();
			for(int i = 0; i < 100; ++i)
				queue.post([&order, &mainSeen, i] { order.push_back(i); mainSeen = mainSeen && pluginLib::mainThread::isCurrentThread(); });
		});
		t.join();

		CHECK(!bgIsMain);
		// nothing runs until the message thread gets to it
		CHECK(order.empty());
		CHECK(spinUntil([&] { return order.size() == 100; }, 2.0));
		bool inOrder = true;
		for(int i = 0; i < static_cast<int>(order.size()); ++i)
			inOrder = inOrder && order[i] == i;
		CHECK(inOrder);
		CHECK(mainSeen);
	}

	void testPostDelayed()
	{
		pluginLib::MainThreadQueue queue;
		bool ran = false;
		const auto start = std::chrono::steady_clock::now();
		std::chrono::steady_clock::time_point ranAt;
		queue.postDelayed(100, [&] { ran = true; ranAt = std::chrono::steady_clock::now(); });
		spinFor(0.05);
		CHECK(!ran);
		CHECK(spinUntil([&] { return ran; }, 2.0));
		CHECK(ranAt - start >= std::chrono::milliseconds(100));

		// several at once fire in deadline order and each only once
		std::vector<int> fired;
		queue.postDelayed(60, [&] { fired.push_back(3); });
		queue.postDelayed(20, [&] { fired.push_back(1); });
		queue.postDelayed(40, [&] { fired.push_back(2); });
		spinFor(0.3);
		CHECK((fired == std::vector<int>{1, 2, 3}));
	}

	// work still pending when its queue is destroyed never runs, whichever thread posted it
	void testQueueDestroyedDropsPending()
	{
		bool mainPosted = false, bgPosted = false, delayed = false, delayedLater = false, control = false;
		pluginLib::MainThreadQueue other;
		{
			pluginLib::MainThreadQueue queue;
			queue.post([&] { mainPosted = true; });
			std::thread t([&] { queue.post([&] { bgPosted = true; }); });
			t.join();
			queue.postDelayed(0, [&] { delayed = true; });
			// a delayed post whose timer already exists when the queue dies
			queue.postDelayed(80, [&] { delayedLater = true; });
			spinFor(0.03);
			CHECK(mainPosted);	// these ran: the queue was alive
			CHECK(bgPosted);
			mainPosted = bgPosted = false;
			queue.post([&] { mainPosted = true; });
			queue.postDelayed(0, [&] { delayed = true; });
			delayed = false;
			other.post([&] { control = true; });
		}
		spinFor(0.2);
		CHECK(!mainPosted);
		CHECK(!delayed);
		CHECK(!delayedLater);
		CHECK(control);	// the instrument: a live queue's post does run in the same spin
	}

	// How many Pulp main-thread sources this binary has on the main run loop: all scopes share one, so it is 0 with no
	// scope and 1 with any, and the run loop's wake-up cost does not grow with the number of scopes. The SDK counts them
	// itself (reading the run loop's description for the source's callback name stopped seeing it once the source was
	// shared, and read 0 for any number of scopes).
	int scopeSources()
	{
		return static_cast<int>(pulp::platform::detail::main_thread_source_count());
	}

	// queues do not each add a run-loop source: many queues share one, and it goes with the last queue
	void testQueuesShareOneScope()
	{
		const int base = scopeSources();
		CHECK(base >= 0);
		{
			std::vector<std::unique_ptr<pluginLib::MainThreadQueue>> queues;
			queues.push_back(std::make_unique<pluginLib::MainThreadQueue>());
			const int withOne = scopeSources();
			for(int i = 0; i < 500; ++i)
				queues.push_back(std::make_unique<pluginLib::MainThreadQueue>());
			const int withMany = scopeSources();
			CHECK(withOne - base <= 1);
			CHECK(withMany == withOne);	// 501 queues add no source beyond the first queue's
			// the instrument's control: the counter sees a source when a scope exists, and a timer's scope of its own
			// shares it, so it adds none
			CHECK(withMany == 1);
			CountingTimer timer;
			CHECK(scopeSources() == withMany);
			// all queues still work
			int ran = 0;
			for(auto& q : queues)
				q->post([&ran] { ++ran; });
			CHECK(spinUntil([&] { return ran == 501; }, 2.0));
		}
		spinFor(0.02);
		CHECK(scopeSources() == base);	// the last queue and the timer gone: nothing left on the run loop
	}

	// tasks posted through different queues run in the order they were posted, each queue's in its own order
	void testQueuesInterleaveInPostOrder()
	{
		pluginLib::MainThreadQueue a, b, c;
		std::vector<int> order;
		pluginLib::MainThreadQueue* queues[3] = {&a, &b, &c};
		std::vector<int> expected;
		for(int i = 0; i < 300; ++i)
		{
			const int which = (i * 7 + i / 3) % 3;
			queues[which]->post([&order, i] { order.push_back(i); });
			expected.push_back(i);
		}
		CHECK(spinUntil([&] { return order.size() == expected.size(); }, 3.0));
		CHECK(order == expected);
	}

	// a destroyed queue's tasks are dropped while the other queues sharing the scope keep running
	void testDestroyedQueueSparesTheOthers()
	{
		pluginLib::MainThreadQueue survivor;
		std::vector<int> order;
		{
			pluginLib::MainThreadQueue doomed;
			for(int i = 0; i < 20; ++i)
			{
				doomed.post([&order, i] { order.push_back(100 + i); });
				survivor.post([&order, i] { order.push_back(i); });
			}
		}
		CHECK(spinUntil([&] { return order.size() >= 20; }, 2.0));
		spinFor(0.05);
		std::vector<int> expected;
		for(int i = 0; i < 20; ++i)
			expected.push_back(i);
		CHECK(order == expected);	// only the survivor's, in order, and none of the destroyed queue's
	}

	void testTimer()
	{
		CountingTimer timer;
		CHECK(!timer.isTimerRunning());
		timer.startTimer(10);
		CHECK(timer.isTimerRunning());
		CHECK(timer.count == 0);	// the first call comes after one interval, not at start
		CHECK(spinUntil([&] { return timer.count >= 5; }, 2.0));
		CHECK(timer.onMain);

		timer.stopTimer();
		CHECK(!timer.isTimerRunning());
		const auto stoppedAt = timer.count;
		spinFor(0.1);
		CHECK(timer.count == stoppedAt);

		// stopping from inside the callback
		timer.count = 0;
		timer.stopAt = 3;
		timer.startTimer(5);
		// wait for the stop, not a fixed time: at background QoS (a build gate lowers it) timers are coalesced
		CHECK(spinUntil([&] { return !timer.isTimerRunning(); }, 5.0));	// fails (does not hang) if the timer never stops
		spinFor(0.05);
		CHECK(timer.count == 3);	// and no call after the one that stopped it
		CHECK(!timer.isTimerRunning());

		// restarting a running timer replaces its interval
		timer.count = 0;
		timer.stopAt = 0;
		timer.startTimer(1000);
		timer.startTimer(10);
		CHECK(spinUntil([&] { return timer.count >= 3; }, 1.0));
		timer.stopTimer();
	}

	void testTimerDestroyedWhileRunning()
	{
		int count = 0;
		{
			struct T final : pluginLib::MainThreadTimer
			{
				explicit T(int& _c) : c(_c) {}
				void timerCallback() override { ++c; }
				int& c;
			} timer(count);
			timer.startTimer(5);
			spinUntil([&] { return count >= 1; }, 1.0);
		}
		const auto before = count;
		spinFor(0.1);
		CHECK(count == before);
		CHECK(before >= 1);
	}
	// A product makes one queue per parameter, thousands per instance. Making and destroying instances over and over leaves no
	// queue registered and no memory behind: the process-wide list of queues once kept a block for every queue ever made.
	size_t liveHeapBytes()
	{
		malloc_zone_pressure_relief(nullptr, 0);
		malloc_statistics_t stats{};
		malloc_zone_statistics(nullptr, &stats);
		return stats.size_in_use;
	}

	void testQueueChurnKeepsTheHeapFlat()
	{
		const size_t registered = pluginLib::mainThreadQueueRegistrySize();
		auto instance = [] {
			std::vector<std::unique_ptr<pluginLib::MainThreadQueue>> queues;
			for(int i = 0; i < 4000; ++i)
				queues.push_back(std::make_unique<pluginLib::MainThreadQueue>());
			CHECK(pluginLib::mainThreadQueueRegistrySize() >= 4000);
		};
		instance();	// warm-up: allocator caches and the shared scope
		const size_t before = liveHeapBytes();
		for(int n = 0; n < 8; ++n)
			instance();
		const double grownMb = (static_cast<double>(liveHeapBytes()) - static_cast<double>(before)) / 1048576.0;
		std::printf("  heap growth over 8 instances of 4000 queues: %.2f MB\n", grownMb);
		CHECK(pluginLib::mainThreadQueueRegistrySize() == registered);
		CHECK(grownMb < 0.5);
	}

}

int main()
{
	testQueuesShareOneScope();	// first: it counts sources before any queue exists, so a scope kept alive after its last queue shows
	testPost();
	testPostDelayed();
	testQueueDestroyedDropsPending();
	testQueuesInterleaveInPostOrder();
	testDestroyedQueueSparesTheOthers();
	testTimer();
	testTimerDestroyedWhileRunning();
	testQueueChurnKeepsTheHeapFlat();
	if(g_failures)
	{
		std::printf("%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("mainThread tests passed\n");
	return 0;
}
