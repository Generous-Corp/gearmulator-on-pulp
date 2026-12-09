// The main screen's usable area for EditorWindowPulp::fitToScreen (macOS: the visible frame, without the menu bar and
// the Dock).

#include "editorWindowPulp.h"

#import <AppKit/AppKit.h>

namespace jucePluginEditorLib
{
	WindowSize EditorWindowPulp::visibleScreenSize()
	{
		NSScreen* screen = NSScreen.mainScreen;
		if (!screen)
			return {0, 0};
		const NSRect r = screen.visibleFrame;
		return {static_cast<int>(r.size.width), static_cast<int>(r.size.height)};
	}
}
