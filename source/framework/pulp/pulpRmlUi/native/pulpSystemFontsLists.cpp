#include "pulpSystemFontsLists.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>

namespace pulpFonts
{
	namespace
	{
		std::string lower(std::string _s)
		{
			std::transform(_s.begin(), _s.end(), _s.begin(), [](const unsigned char _c) { return static_cast<char>(std::tolower(_c)); });
			return _s;
		}
	}

	std::vector<Group> windowsGroups(const std::filesystem::path& _fonts)
	{
		const auto g = [&](std::initializer_list<const char*> _names)
		{
			Group r;
			for (const auto* n : _names)
				r.push_back(_fonts / n);
			return r;
		};
		return {
			g({"YuGothR.ttc", "meiryo.ttc", "msgothic.ttc"}),
			g({"msyh.ttc", "msyh.ttf", "simsun.ttc"}),
			g({"msjh.ttc", "msjh.ttf", "mingliu.ttc"}),
			g({"malgun.ttf", "gulim.ttc"}),
			g({"arialuni.ttf"}),
		};
	}

	std::map<std::string, std::filesystem::path> scanInstalledFonts(const std::vector<std::filesystem::path>& _roots)
	{
		std::map<std::string, std::filesystem::path> installed;
		for (const auto& root : _roots)
		{
			std::error_code ec;
			if (!std::filesystem::is_directory(root, ec))
				continue;
			std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
			for (; !ec && it != end; it.increment(ec))
			{
				std::error_code e2;
				if (!it->is_regular_file(e2))
					continue;
				const auto ext = lower(it->path().extension().string());
				if (ext == ".ttf" || ext == ".ttc" || ext == ".otf")
					installed.emplace(lower(it->path().filename().string()), it->path());
			}
		}
		return installed;
	}

	std::vector<Group> linuxGroups(const std::map<std::string, std::filesystem::path>& _installed)
	{
		const auto g = [&](std::initializer_list<const char*> _names)
		{
			Group r;
			for (const auto* n : _names)
				if (const auto it = _installed.find(lower(n)); it != _installed.end())
					r.push_back(it->second);
			return r;
		};
		return {
			g({"NotoSansCJK-Regular.ttc", "NotoSansCJKjp-Regular.otf", "NotoSansJP-Regular.otf", "ipagp.ttf", "VL-PGothic-Regular.ttf"}),
			g({"DroidSansFallbackFull.ttf", "DroidSansFallback.ttf", "wqy-microhei.ttc", "wqy-zenhei.ttc"}),
			g({"NanumGothic.ttf", "UnDotum.ttf"}),
			g({"DejaVuSans.ttf", "FreeSans.ttf", "unifont.otf", "unifont.ttf"}),
		};
	}
}
