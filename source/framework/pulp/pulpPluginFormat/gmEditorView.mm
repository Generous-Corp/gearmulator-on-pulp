#include "gmEditorView.h"

#import <AppKit/AppKit.h>

namespace pulpPluginLib
{
	bool gmSetNativeViewSize(void* _view, const int _width, const int _height)
	{
		NSView* view = (__bridge NSView*)_view;
		if (!view)
			return false;
		const NSSize wanted = NSMakeSize(_width, _height);
		if (!NSEqualSizes(view.frame.size, wanted))
			[view setFrameSize:wanted];
		return true;
	}
}
