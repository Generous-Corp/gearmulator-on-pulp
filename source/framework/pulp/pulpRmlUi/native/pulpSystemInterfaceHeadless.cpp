// The platform halves of SystemInterface and helper (clipboard, mouse state) where the Pulp lane has no native
// surface yet (Linux). The clipboard is this process's own: text copied in the editor pastes back into it, and
// nothing reaches or comes from the desktop's clipboard. macOS: pulpSystemInterfaceClipboard.mm, rmlHelperPulp.mm.

#include "juceRmlUi/rmlHelper.h"
#include "juceRmlUi/rmlSystemInterface.h"

#include <mutex>
#include <string>

namespace juceRmlUi
{
	namespace
	{
		std::mutex g_clipboardMutex;
		std::string g_clipboard;
	}

	void SystemInterface::SetClipboardText(const Rml::String& _text)
	{
		std::lock_guard lock(g_clipboardMutex);
		g_clipboard = _text;
	}

	void SystemInterface::GetClipboardText(Rml::String& _text)
	{
		std::lock_guard lock(g_clipboardMutex);
		_text = g_clipboard;
	}
}

namespace juceRmlUi::helper
{
	bool isAnyMouseButtonDown()
	{
		// no pointer reaches a headless editor
		return false;
	}
}
