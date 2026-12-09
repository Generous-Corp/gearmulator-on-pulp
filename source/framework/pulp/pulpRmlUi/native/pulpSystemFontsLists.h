#pragma once

// The fallback font lists by platform, as groups of candidate files in order (the first installed file of a group is
// used): the same lists as the original build's juceRmlUi/rmlSystemFonts.cpp. Pure functions over paths, so a test checks
// them against a folder of stand-in files on any platform.

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace pulpFonts
{
	using Group = std::vector<std::filesystem::path>;

	// Windows: _fonts_ is the system's Fonts folder. Japanese first, then Simplified and Traditional Chinese, Korean and
	// a wide-coverage face that Office installs.
	std::vector<Group> windowsGroups(const std::filesystem::path& _fonts);

	// Linux: every .ttf, .ttc and .otf under the roots, by lower-case file name (the first root that has a name wins)
	std::map<std::string, std::filesystem::path> scanInstalledFonts(const std::vector<std::filesystem::path>& _roots);

	// Linux: the groups of the files found, by name, in fallback order; a name that is not installed is left out
	std::vector<Group> linuxGroups(const std::map<std::string, std::filesystem::path>& _installed);
}
