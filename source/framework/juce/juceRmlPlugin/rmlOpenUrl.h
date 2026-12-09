#pragma once

#include <functional>
#include <string>

namespace rmlPlugin
{
	// Links come from skins, which may be third-party: only http and https with a host
	// ("https://host...") and mailto are opened. file:, custom schemes and anything else are refused
	// and logged. Case-insensitive scheme.
	bool isAllowedUrl(const std::string& _url);

	// Opens an allowed link in the default browser (mail client for mailto). Returns false, after
	// logging, for a refused link or a failed open.
	bool openUrl(const std::string& _url);

	// Replaces the platform opener, for tests; an empty function restores it.
	void setUrlOpener(std::function<bool(const std::string&)> _opener);

	// The framework's own opener, implemented per frontend (rmlOpenUrlJuce.cpp for JUCE builds).
	bool openUrlWithPlatform(const std::string& _url);
}
