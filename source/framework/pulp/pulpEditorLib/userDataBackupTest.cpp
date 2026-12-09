// The one-time backup of the original's files (userDataBackup::backupOnce), in a temporary data folder:
// - the first run copies config/ (the settings file, MIDI learn, a MIDI matrix preset) and patchmanager/ into one
//   pulp-backup-* folder, byte for byte, and leaves the data folder exactly as it was;
// - a second run makes no new backup and leaves the first one untouched, even after the user's files changed;
// - an interrupted copy (a .partial folder) is not taken for a backup;
// - a missing data folder makes nothing. Exit 0 on success; every failure is printed.

#include "userDataBackup.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

#include <unistd.h>

namespace
{
	namespace fs = std::filesystem;
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::string read(const fs::path& _p)
	{
		std::ifstream f(_p, std::ios::binary);
		return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
	}

	void write(const fs::path& _p, const std::string& _s)
	{
		fs::create_directories(_p.parent_path());
		std::ofstream(_p, std::ios::binary) << _s;
	}

	// every file under _root, by relative path, with its content
	std::map<std::string, std::string> tree(const fs::path& _root, const bool _skipBackups = false)
	{
		std::map<std::string, std::string> out;
		for (auto it = fs::recursive_directory_iterator(_root); it != fs::recursive_directory_iterator(); ++it)
		{
			const auto rel = fs::relative(it->path(), _root).string();
			if (_skipBackups && (rel.rfind(jucePluginEditorLib::userDataBackup::g_prefix, 0) == 0 || rel.rfind(".pulp-backup-", 0) == 0))
			{
				if (it->is_directory())
					it.disable_recursion_pending();
				continue;
			}
			if (it->is_regular_file())
				out[rel] = read(it->path());
		}
		return out;
	}

	std::vector<fs::path> backups(const fs::path& _data)
	{
		std::vector<fs::path> out;
		for (const auto& e : fs::directory_iterator(_data))
			if (e.is_directory() && e.path().filename().string().rfind(jucePluginEditorLib::userDataBackup::g_prefix, 0) == 0)
				out.push_back(e.path());
		return out;
	}
}

int main()
{
	using jucePluginEditorLib::userDataBackup::backupOnce;
	const auto root = fs::temp_directory_path() / ("pulpUserDataBackupTest-" + std::to_string(::getpid()));
	fs::remove_all(root);
	const auto data = root / "The Usual Suspects" / "Product";

	write(data / "config" / "Product.xml", "<settings scale=\"150\"/>\n");
	write(data / "config" / "midilearn" / "__default.json", "{\"learn\":1}\n");
	write(data / "config" / "routing.mmcfg", std::string("\x00\x01\x02", 3));
	write(data / "patchmanager" / "patchmanagerdb.json", "{ \"datasources\": [ { \"type\": \"folder\", \"name\": \"/x\" } ] }\n");
	write(data / "patchmanager" / "patchmanagerdb.cache", std::string(300, '\x7f'));
	write(data / "roms" / "rom.bin", "ROM");	// not user data: not copied
	const auto before = tree(data);

	// the first run
	const auto made = backupOnce(data.string() + "/");
	check(!made.empty() && fs::is_directory(made), "the first run makes a backup: " + made);
	check(backups(data).size() == 1, "one backup folder");
	if (!made.empty())
	{
		const auto copy = tree(made);
		std::map<std::string, std::string> expected;
		for (const auto& [k, v] : before)
			if (k.rfind("config/", 0) == 0 || k.rfind("patchmanager/", 0) == 0)
				expected[k] = v;
		check(copy == expected, "the backup holds config/ and patchmanager/ byte for byte (" + std::to_string(copy.size()) + " files)");
		check(!copy.count("roms/rom.bin"), "ROMs are not copied");
	}
	check(tree(data, true) == before, "the data folder is as it was");

	// the user's files change, then a second run
	write(data / "config" / "Product.xml", "<settings scale=\"200\"/>\n");
	const auto firstBackup = made.empty() ? std::map<std::string, std::string>{} : tree(made);
	const auto again = backupOnce(data.string() + "/");
	check(again.empty() && backups(data).size() == 1, "a second run makes no new backup");
	check(!made.empty() && tree(made) == firstBackup, "the first backup is untouched");

	// an interrupted copy is not a backup
	{
		const auto data2 = root / "The Usual Suspects" / "Other";
		write(data2 / "config" / "Other.xml", "<s/>\n");
		fs::create_directories(data2 / ".pulp-backup-2026-01-01-000000.partial" / "config");
		const auto m = backupOnce(data2.string());
		check(!m.empty() && backups(data2).size() == 1 && read(fs::path(m) / "config" / "Other.xml") == "<s/>\n",
			"after an interrupted copy the next run makes a complete backup");
		check(fs::is_directory(data2 / ".pulp-backup-2026-01-01-000000.partial"), "the interrupted copy is left in place");
	}

	// no data folder: nothing
	{
		const auto missing = root / "The Usual Suspects" / "Missing";
		check(backupOnce(missing.string()).empty() && !fs::exists(missing), "nothing for a missing data folder");
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "ok");
	return g_failures ? 1 : 0;
}
