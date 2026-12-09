#pragma once

#include <string>

namespace jucePluginEditorLib
{
	// The folder of the running application, where a file dialog opens when the product has no folder of its own: on
	// macOS the folder that holds the app bundle (or the executable's folder), on Linux the folder of /proc/self/exe,
	// on Windows the folder of the process's executable. Empty when it cannot be told.
	std::string executableFolder();
}
