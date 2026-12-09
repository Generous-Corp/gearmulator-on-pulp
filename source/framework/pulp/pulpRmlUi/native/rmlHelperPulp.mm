// Pulp counterpart of the mouse-state half of juceRmlUi/rmlHelperJuce.cpp.
//
// isAnyMouseButtonDown: the framework answers from the modifier state it tracked from the last mouse event it
// saw; here the window server answers ([NSEvent pressedMouseButtons]). The one caller,
// FocusedParameter's mouseover, asks while the pointer is over the editor, where both see the same
// press; a button held down in another app reads as pressed here and as not pressed in framework.

#include "juceRmlUi/rmlHelper.h"

#import <AppKit/AppKit.h>

namespace juceRmlUi::helper
{
	bool isAnyMouseButtonDown()
	{
		return [NSEvent pressedMouseButtons] != 0;
	}
}
