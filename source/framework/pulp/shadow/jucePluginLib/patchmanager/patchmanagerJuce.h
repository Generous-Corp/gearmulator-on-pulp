#pragma once

// Pulp shadow of jucePluginLib/patchmanager/patchmanagerJuce.h: the same MessageThreadDriver over
// the main-thread seam (pluginLib::MainThreadTimer and MainThreadQueue) instead of the framework's Timer type and
// The framework's AsyncUpdater type. Counterpart: pulpPluginLib/patchmanagerPulp.cpp.

#include "jucePluginLib/mainThread.h"

#include <atomic>

namespace pluginLib::patchManager
{
	class PatchManager;

	// Runs a patch manager's processPending() on the message thread: every 200 ms, and when the patch
	// manager says something is pending (coalesced, as the framework's AsyncUpdater type). Destroy it before the
	// patch manager.
	class MessageThreadDriver final : MainThreadTimer
	{
	public:
		explicit MessageThreadDriver(PatchManager& _pm);
		~MessageThreadDriver() override;

		MessageThreadDriver(const MessageThreadDriver&) = delete;
		MessageThreadDriver& operator = (const MessageThreadDriver&) = delete;

	private:
		void timerCallback() override;

		PatchManager& m_pm;
		std::atomic<bool> m_updatePending{false};
		// last, so that it is destroyed first and drops a pending update
		MainThreadQueue m_queue;
	};
}
