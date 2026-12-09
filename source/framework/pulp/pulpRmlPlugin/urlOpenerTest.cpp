// rmlPlugin::openUrl, shared by both frontends: skin links reach the opener only for http(s) with a
// host and mailto. A recording opener stands in for the browser. Refused: file:, custom schemes,
// javascript:, a scheme-less path, http without a host. The recording opener seeing exactly the
// allowed links is the control: a refusal is the rule, not an opener that never runs.

#include "juceRmlPlugin/rmlOpenUrl.h"

#include <cstdio>
#include <string>
#include <vector>

int main()
{
	int failures = 0;
	std::vector<std::string> opened;
	rmlPlugin::setUrlOpener([&](const std::string& _url) { opened.push_back(_url); return true; });

	const std::vector<std::string> allowed = {"https://www.example.com/x", "http://example.com", "HTTPS://Example.com", "mailto:someone@example.com"};
	const std::vector<std::string> refused = {"file:///etc/hosts", "x-app:open?thing=1", "x-app:foo", "javascript:alert(1)", "/etc/hosts",
		"http:/nohost", "https:///etc/hosts", "ftp://example.com", "mailto:", ":nothing", ""};

	for (const auto& u : allowed)
	{
		const bool ok = rmlPlugin::openUrl(u);
		std::printf("%s allowed %s\n", ok ? "ok  " : "FAIL", u.c_str());
		failures += ok ? 0 : 1;
	}
	for (const auto& u : refused)
	{
		const bool ok = !rmlPlugin::openUrl(u) && !rmlPlugin::isAllowedUrl(u);
		std::printf("%s refused '%s'\n", ok ? "ok  " : "FAIL", u.c_str());
		failures += ok ? 0 : 1;
	}

	const bool exact = opened == allowed;
	std::printf("%s the opener saw exactly the %zu allowed links (%zu calls)\n", exact ? "ok  " : "FAIL", allowed.size(), opened.size());
	failures += exact ? 0 : 1;

	rmlPlugin::setUrlOpener({});
	std::printf("%s (%d failures)\n", failures ? "FAIL" : "OK", failures);
	return failures ? 1 : 0;
}
