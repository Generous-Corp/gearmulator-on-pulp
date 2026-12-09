#pragma once

namespace pulpPluginLib
{
	// Give the editor's native view (an NSView on macOS) the size in points when its frame differs; false when there
	// is no view. A host that negotiates the size through the plug-in (CLAP's set_size) leaves the plug-in's view to
	// the plug-in, where an AU v2 host resizes the container the view follows.
	bool gmSetNativeViewSize(void* _view, int _width, int _height);
}
