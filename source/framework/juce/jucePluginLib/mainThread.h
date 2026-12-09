#pragma once

#include <cstdint>
#include <functional>
#include <memory>

namespace pluginLib
{
	// The message thread, the one the UI and the host's main-thread callbacks run on, without
	// naming the framework that owns it. mainThreadJuce.cpp implements this for JUCE builds.

	namespace mainThread
	{
		// True if the message thread exists and the caller runs on it.
		bool isCurrentThread();

		// True if there is a message thread at all. A test without one has no thread to post to.
		bool exists();
	}

	// Owner of the work an object schedules on the message thread. Work posted through a queue
	// runs only while the queue exists: destroying it drops everything still pending, so a
	// callback never reaches an object that is gone. Declare it as the last member of its owner
	// so that it is destroyed first. Construct and destroy it on the message thread.
	class MainThreadQueue
	{
	public:
		MainThreadQueue();
		~MainThreadQueue();

		MainThreadQueue(const MainThreadQueue&) = delete;
		MainThreadQueue& operator=(const MainThreadQueue&) = delete;

		// Runs _func on the message thread later, in posting order. May be called from any thread.
		void post(std::function<void()> _func);

		// Runs _func on the message thread after roughly _delayMs milliseconds. May be called from any thread.
		void postDelayed(uint32_t _delayMs, std::function<void()> _func);

		struct Impl;

	private:
		std::shared_ptr<Impl> m_impl;
	};

	// Calls timerCallback() on the message thread every intervalMs milliseconds while running.
	// Start, stop and destroy it on the message thread.
	class MainThreadTimer
	{
	public:
		MainThreadTimer();
		virtual ~MainThreadTimer();

		MainThreadTimer(const MainThreadTimer&) = delete;
		MainThreadTimer& operator=(const MainThreadTimer&) = delete;

		void startTimer(int _intervalMs);
		void stopTimer();
		bool isTimerRunning() const;

		virtual void timerCallback() = 0;

		struct Impl;

	private:
		std::unique_ptr<Impl> m_impl;
	};
}
