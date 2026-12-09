// pluginLib::MainThreadQueue and MainThreadTimer on Pulp's main-thread layer
// (pulp::platform::MainThreadScope and MainThreadTimer). That layer runs work in the common
// run-loop modes, so it keeps running during menu tracking, live resize and modal panels, and
// destroying a scope withdraws everything it still holds, so nothing calls into a plug-in
// binary after its owner is gone.

#include "jucePluginLib/mainThread.h"

#include <pulp/platform/main_thread.hpp>

#include <chrono>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace pluginLib
{
	namespace mainThread
	{
		bool isCurrentThread()
		{
			return pulp::platform::is_main_thread();
		}

		// Pulp always has a main thread: the host's, or the one the test runner drives
		bool exists()
		{
			return true;
		}
	}

	namespace
	{
		// One run-loop source per MainThreadScope is added to the main run loop, and the run loop walks every source on
		// each pass, signalled or not. A scope per queue costs that walk once per object: a product with thousands of
		// parameters, each owning a queue, made every idle wake-up scan thousands of sources. The queues therefore share
		// one scope, alive while any queue exists, and each queue drops its own pending work through a token.
		//
		// Off Apple the main thread is the host's, and Pulp's main-thread layer exists only while the host lends a run loop
		// (a VST3 view's setFrame, a CLAP gui_create). A processor, and so its queues, is made before that: a scope made
		// then refuses every post for good. Such a scope is not live; the queues keep what is posted meanwhile, and
		// rebindMainThreadQueues() moves them to a scope of the lent loop when an editor attaches.
		struct SharedScope
		{
			std::unique_ptr<pulp::platform::MainThreadScope> scope = std::make_unique<pulp::platform::MainThreadScope>();
			pulp::platform::MainThreadScope::Handle handle = scope->handle();
			bool live = pulp::platform::main_thread_supported();
		};

		std::mutex g_sharedScopeMutex;
		std::weak_ptr<SharedScope> g_sharedScope;

		std::shared_ptr<SharedScope> acquireSharedScope()
		{
			std::lock_guard lock(g_sharedScopeMutex);
			auto shared = g_sharedScope.lock();
			if (!shared || (!shared->live && pulp::platform::main_thread_supported()))
			{
				shared = std::make_shared<SharedScope>();	// first queue: constructed on the main thread, like every queue
				g_sharedScope = shared;
			}
			return shared;
		}
	}

	struct MainThreadQueue::Impl
	{
		std::mutex mutex;
		std::shared_ptr<SharedScope> shared = acquireSharedScope();
		// destroyed with the queue; a posted task that finds it gone is dropped
		std::shared_ptr<int> token = std::make_shared<int>(0);
		// posts made while the scope was not live
		std::vector<std::function<void()>> pending;
		// one-shot timers of postDelayed, main thread only; each removes itself after it fired
		std::list<pulp::platform::MainThreadTimer> delayed;
	};

	namespace
	{
		std::mutex g_registryMutex;

		// Every live queue, so an editor that attaches can move them to its run loop. A queue removes itself when it dies:
		// a weak reference left behind keeps the queue's whole allocation, and a registry that only ever grew held about
		// 170 bytes per parameter of every instance ever made, for the life of the process.
		std::unordered_map<MainThreadQueue::Impl*, std::weak_ptr<MainThreadQueue::Impl>>& registry()
		{
			static auto* r = new std::unordered_map<MainThreadQueue::Impl*, std::weak_ptr<MainThreadQueue::Impl>>();	// never destroyed: queues outlive static destruction in a host
			return *r;
		}
	}

	size_t mainThreadQueueRegistrySize()
	{
		std::lock_guard lock(g_registryMutex);
		return registry().size();
	}

	MainThreadQueue::MainThreadQueue() : m_impl(std::make_shared<Impl>())
	{
		std::lock_guard lock(g_registryMutex);
		registry().emplace(m_impl.get(), m_impl);
	}

	MainThreadQueue::~MainThreadQueue()
	{
		std::lock_guard lock(g_registryMutex);
		registry().erase(m_impl.get());
	}

	void MainThreadQueue::post(std::function<void()> _func)
	{
		auto task = [alive = std::weak_ptr<int>(m_impl->token), func = std::make_shared<std::function<void()>>(std::move(_func))]
		{
			if (alive.lock())
				(*func)();
		};
		std::lock_guard lock(m_impl->mutex);
		if (m_impl->shared->live)
			m_impl->shared->handle.post(std::move(task));
		else
			m_impl->pending.push_back(std::move(task));
	}

	void MainThreadQueue::postDelayed(const uint32_t _delayMs, std::function<void()> _func)
	{
		// the timer has to be created on the main thread; the shared scope's post gets there, and the task is dropped if
		// the queue died first
		Impl* impl = m_impl.get();
		post([impl, _delayMs, func = std::move(_func)]() mutable
		{
			auto& timers = impl->delayed;
			auto fire = std::make_shared<std::function<void()>>(std::move(func));
			// on_fire is fixed at construction, so it learns the timer's place in the list afterwards
			auto self = std::make_shared<std::list<pulp::platform::MainThreadTimer>::iterator>();
			*self = timers.emplace(timers.end(), *impl->shared->scope, [impl, fire, self]
			{
				auto f = std::move(*fire);
				auto* list = &impl->delayed;
				const auto pos = *self;
				list->erase(pos);	// destroying a timer from its own on_fire is allowed; captures are not used after this
				if(f)
					f();
			});
			(*self)->fire_after(std::chrono::milliseconds(_delayMs));
		});
	}

	void rebindMainThreadQueues()
	{
		if (!pulp::platform::main_thread_supported())
			return;
		std::vector<std::shared_ptr<MainThreadQueue::Impl>> queues;
		{
			std::lock_guard lock(g_registryMutex);
			for (const auto& entry : registry())
				if (auto q = entry.second.lock())
					queues.push_back(std::move(q));
		}
		// one scope of the loop lent now for every queue (a scope of a loop that has since gone is replaced as well)
		auto scope = std::make_shared<SharedScope>();
		{
			std::lock_guard lock(g_sharedScopeMutex);
			g_sharedScope = scope;
		}
		for (auto& q : queues)
		{
			std::lock_guard lock(q->mutex);
			q->delayed.clear();
			q->shared = scope;
			for (auto& task : q->pending)
				scope->handle.post(std::move(task));
			q->pending.clear();
		}
	}

	struct MainThreadTimer::Impl
	{
		explicit Impl(MainThreadTimer& _owner) : timer(scope, [&_owner] { _owner.timerCallback(); }) {}

		pulp::platform::MainThreadScope scope;
		pulp::platform::MainThreadTimer timer;
	};

	MainThreadTimer::MainThreadTimer() : m_impl(std::make_unique<Impl>(*this))
	{
	}

	MainThreadTimer::~MainThreadTimer()
	{
		m_impl->timer.cancel();
	}

	void MainThreadTimer::startTimer(const int _intervalMs)
	{
		m_impl->timer.fire_every(std::chrono::milliseconds(_intervalMs > 0 ? _intervalMs : 1));
	}

	void MainThreadTimer::stopTimer()
	{
		m_impl->timer.cancel();
	}

	bool MainThreadTimer::isTimerRunning() const
	{
		return m_impl->timer.pending();
	}
}
