// Pulp counterpart of juceRmlPlugin/rmlOpenUrlJuce.cpp: the framework's opener is Pulp's platform
// layer. rmlPlugin::openUrl (rmlOpenUrl.cpp, shared by both frontends) has already refused anything
// but http(s) with a host and mailto; pulp::platform::open_url applies the same rule again.

#include "juceRmlPlugin/rmlOpenUrl.h"

#include <pulp/platform/open_url.hpp>

namespace rmlPlugin
{
	bool openUrlWithPlatform(const std::string& _url)
	{
		return pulp::platform::open_url(_url) == pulp::platform::OpenUrlResult::opened;
	}
}
