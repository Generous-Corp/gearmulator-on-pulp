// The fallback font lists against a folder of stand-in files (pulpSystemFontsLists.h), on any platform.

#include "pulpSystemFontsLists.h"

#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;

namespace
{
	int g_failed = 0;
	void check(const bool _ok, const char* _what)
	{
		std::printf("%s  %s\n", _ok ? "ok  " : "FAIL", _what);
		if (!_ok)
			++g_failed;
	}
	void touch(const fs::path& _p)
	{
		fs::create_directories(_p.parent_path());
		std::ofstream(_p) << "x";
	}
}

int main()
{
	const fs::path base = fs::temp_directory_path() / ("gm-fonts-test-" + std::to_string(reinterpret_cast<std::uintptr_t>(&g_failed)));
	fs::create_directories(base);
	const fs::path a = base / "share", b = base / "home";

	// distributions nest fonts by family; names are matched case-insensitively
	touch(a / "opentype/noto/NotoSansCJK-Regular.ttc");
	touch(a / "truetype/dejavu/DejaVuSans.ttf");
	touch(a / "truetype/dejavu/DejaVuSans-Bold.ttf");
	touch(a / "truetype/nanum/NANUMGOTHIC.TTF");
	touch(a / "truetype/readme.txt");
	touch(b / "DejaVuSans.ttf");	// the same name in a later root: the first root wins

	const auto installed = pulpFonts::scanInstalledFonts({a, b, base / "missing"});
	check(installed.size() == 4, "four font files found, the text file and the missing root ignored");
	check(installed.count("nanumgothic.ttf") == 1, "names are lower-cased");
	check(installed.at("dejavusans.ttf").string().find("share") != std::string::npos, "the first root wins for a repeated name");

	const auto groups = pulpFonts::linuxGroups(installed);
	check(groups.size() == 4, "four groups");
	check(groups[0].size() == 1 && groups[0][0].filename() == "NotoSansCJK-Regular.ttc", "Japanese group: Noto CJK");
	check(groups[1].empty(), "Chinese group: none installed");
	check(groups[2].size() == 1 && groups[2][0].filename() == "NANUMGOTHIC.TTF", "Korean group: Nanum Gothic by case-insensitive name");
	check(groups[3].size() == 1 && groups[3][0].filename() == "DejaVuSans.ttf", "wide group: DejaVu Sans only (Bold is not a candidate)");

	// control: with nothing installed no group has a file
	const auto none = pulpFonts::linuxGroups(pulpFonts::scanInstalledFonts({base / "missing"}));
	size_t n = 0;
	for (const auto& g : none)
		n += g.size();
	check(n == 0, "control: no fonts installed gives empty groups");

	const auto win = pulpFonts::windowsGroups("C:/Windows/Fonts");
	check(win.size() == 5 && win[0][0].filename() == "YuGothR.ttc" && win[3][1].filename() == "gulim.ttc" && win[4][0].filename() == "arialuni.ttf",
		"Windows groups: Yu Gothic first, Korean second entry gulim, Arial Unicode last");

	std::error_code ec;
	fs::remove_all(base, ec);
	std::printf("%s\n", g_failed ? "FAILED" : "all rows passed");
	return g_failed ? 1 : 0;
}
