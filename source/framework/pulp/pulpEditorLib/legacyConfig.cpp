#include "legacyConfig.h"

#include "baseLib/filesystem.h"

#include <filesystem>
#include <system_error>

namespace jucePluginEditorLib::legacyConfig
{
	Processor::LegacyConfigOptions optionsFor(const char* _appName)
	{
		Processor::LegacyConfigOptions opts;
		opts.applicationName = _appName;
		opts.filenameSuffix = ".settings";
		opts.folderName = _appName;
		opts.osxLibrarySubFolder = std::string("Application Support/") + _appName;
		return opts;
	}

	std::string defaultFile(const Processor::LegacyConfigOptions& _o)
	{
#ifdef __APPLE__
		auto home = baseLib::filesystem::getHomeDirectory();
		if (home.empty())
			return {};
		if (home.back() != '/')
			home += '/';
		return home + "Library/" + _o.osxLibrarySubFolder + "/" + _o.folderName + "/" + _o.applicationName + _o.filenameSuffix;
#elif defined(__linux__)
		// measured with the original build's own options on Linux (Linux): the home folder
		// itself, not ~/.config, and not XDG_CONFIG_HOME
		auto home = baseLib::filesystem::getHomeDirectory();
		if (home.empty())
			return {};
		if (home.back() != '/')
			home += '/';
		return home + _o.folderName + "/" + _o.applicationName + _o.filenameSuffix;
#else
		(void)_o;
		return {};
#endif
	}

	std::string testProductFolder(const std::string& _dataFolder)
	{
		std::string f = _dataFolder;
		while (!f.empty() && (f.back() == '/' || f.back() == '\\'))
			f.pop_back();
		return f + ".pulp/";
	}

	std::string migrate(const std::string& _oldFile, const std::string& _newFile)
	{
		if (_oldFile.empty())
			return _newFile;

		namespace fs = std::filesystem;
		std::error_code ec;
		const auto oldPath = fs::u8path(_oldFile);
		const auto newPath = fs::u8path(_newFile);

		if (!fs::is_regular_file(oldPath, ec))
			return _newFile;

		fs::create_directories(newPath.parent_path(), ec);
		if (!fs::copy_file(oldPath, newPath, fs::copy_options::overwrite_existing, ec) || ec)
			return _oldFile;

		fs::remove(oldPath, ec);
		return _newFile;
	}
}
