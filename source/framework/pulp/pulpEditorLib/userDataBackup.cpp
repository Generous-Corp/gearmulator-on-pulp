#include "userDataBackup.h"

#include <ctime>
#include <filesystem>
#include <system_error>

namespace jucePluginEditorLib::userDataBackup
{
	namespace fs = std::filesystem;

	namespace
	{
		bool hasBackup(const fs::path& _dataFolder)
		{
			std::error_code ec;
			for (auto it = fs::directory_iterator(_dataFolder, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
			{
				if (it->is_directory(ec) && it->path().filename().string().rfind(g_prefix, 0) == 0)
					return true;
			}
			return false;
		}

		std::string stamp()
		{
			const auto t = std::time(nullptr);
			std::tm tm{};
#ifdef _WIN32
			localtime_s(&tm, &t);
#else
			localtime_r(&t, &tm);
#endif
			char buf[32];
			std::strftime(buf, sizeof(buf), "%Y-%m-%d-%H%M%S", &tm);
			return buf;
		}
	}

	std::string backupOnce(const std::string& _dataFolder)
	{
		std::error_code ec;
		const fs::path data(_dataFolder);

		if (_dataFolder.empty() || !fs::is_directory(data, ec))
			return {};

		if (hasBackup(data))
			return {};

		const auto name = std::string(g_prefix) + stamp();
		const auto partial = data / ("." + name + ".partial");
		const auto target = data / name;

		if (fs::exists(partial, ec) || fs::exists(target, ec))
			return {};

		if (!fs::create_directory(partial, ec))
			return {};

		for (const char* sub : {"config", "patchmanager"})
		{
			const auto from = data / sub;
			if (!fs::is_directory(from, ec))
				continue;
			fs::copy(from, partial / sub, fs::copy_options::recursive, ec);
			if (ec)
				return {};
		}

		fs::rename(partial, target, ec);
		if (ec)
			return {};

		return target.string();
	}
}
