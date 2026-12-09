// Pulp counterpart of jucePluginLib/patchmanager/patchmanagerJuce.cpp. the original framework's driver did nothing
// without a message manager; the Pulp lane always has its main thread, so it always drives.

#include "jucePluginLib/patchmanager/patchmanagerJuce.h"
#include "jucePluginLib/patchmanager/patchmanager.h"

namespace pluginLib::patchManager
{
	MessageThreadDriver::MessageThreadDriver(PatchManager& _pm) : m_pm(_pm)
	{
		startTimer(200);

		m_pm.setPendingNotifier([this]
		{
			// The framework's AsyncUpdater type's triggerAsyncUpdate: one pending update however often it is triggered
			if (m_updatePending.exchange(true))
				return;
			m_queue.post([this]
			{
				m_updatePending = false;
				m_pm.processPending();
			});
		});
	}

	MessageThreadDriver::~MessageThreadDriver()
	{
		m_pm.setPendingNotifier({});
		stopTimer();
	}

	void MessageThreadDriver::timerCallback()
	{
		m_pm.processPending();
	}
}
