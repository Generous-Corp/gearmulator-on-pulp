// Linked into every Pulp-lane test executable (frontend.cmake): turns on the test guard before main, so a test
// that reaches a real Finder reveal, file dialog or alert aborts instead of showing it (pulpMessageBox.h)

#include "pulpMessageBox.h"

namespace
{
	struct EnableTestGuard
	{
		EnableTestGuard() { genericUI::pulpMessageBox::enableTestGuard(); }
	};
	const EnableTestGuard g_enableTestGuard;
}
