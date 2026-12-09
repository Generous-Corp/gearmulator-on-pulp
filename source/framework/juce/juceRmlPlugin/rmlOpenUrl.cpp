#include "rmlOpenUrl.h"

#include "dsp56kBase/logging.h"

#include <cctype>
#include <mutex>

namespace rmlPlugin
{
	namespace
	{
		std::mutex g_openerMutex;
		std::function<bool(const std::string&)> g_opener;
	}

	bool isAllowedUrl(const std::string& _url)
	{
		const auto colon = _url.find(':');
		if (colon == std::string::npos || colon == 0)
			return false;

		std::string scheme;
		for (size_t i = 0; i < colon; ++i)
			scheme.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(_url[i]))));

		if (scheme == "mailto")
			return _url.size() > colon + 1;

		if (scheme != "http" && scheme != "https")
			return false;

		// a web link needs a host: "https://host"
		const auto rest = _url.substr(colon + 1);
		return rest.size() > 2 && rest[0] == '/' && rest[1] == '/' && rest[2] != '/';
	}

	bool openUrl(const std::string& _url)
	{
		if (!isAllowedUrl(_url))
		{
			LOG("Refused to open link '" << _url << "': only http, https and mailto links are opened");
			return false;
		}

		std::function<bool(const std::string&)> opener;
		{
			std::scoped_lock lock(g_openerMutex);
			opener = g_opener;
		}

		const bool ok = opener ? opener(_url) : openUrlWithPlatform(_url);
		if (!ok)
			LOG("Failed to open link '" << _url << "'");
		return ok;
	}

	void setUrlOpener(std::function<bool(const std::string&)> _opener)
	{
		std::scoped_lock lock(g_openerMutex);
		g_opener = std::move(_opener);
	}
}
