// A product's own presets folder in the patch database (DB::setOwnPresetsFolder): once the stored data sources are
// loaded the folder becomes a folder data source and its patches are listed, unless it is missing, holds no file, or
// is one already, whatever the spelling of its path. The database is the real one on scratch folders, started the way
// a product's patch manager starts it. Every measurement has a control that must read the other way.

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "jucePluginLib/patchdb/datasource.h"
#include "jucePluginLib/patchdb/db.h"
#include "jucePluginLib/patchdb/patch.h"

namespace fs = std::filesystem;
using namespace pluginLib::patchDB;

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	class TestDb final : public DB
	{
	public:
		// _ownPresets empty: a database whose product names no presets folder
		TestDb(const fs::path& _settings, const std::string& _ownPresets) : DB(_settings.string())
		{
			if (!_ownPresets.empty())
				setOwnPresetsFolder(_ownPresets);
			startLoaderThread();
		}

		~TestDb() override { stopLoaderThread(); }

		bool requestPatchForPart(Data&, uint32_t, uint64_t) override { return false; }
		bool loadRomData(DataList&, uint32_t, uint32_t) override { return false; }

		PatchPtr initializePatch(Data&& _sysex, const std::string& _name) override
		{
			const auto patch = std::make_shared<Patch>();
			patch->sysex = std::move(_sysex);
			patch->name = _name.empty() ? "Preset" : _name;
			patch->setHashFromMessages(7, 2);
			return patch;
		}

		Data applyModifications(const PatchPtr&, const pluginLib::FileType&, pluginLib::ExportType) const override { return {}; }

		void processDirty(const Dirty& _dirty) override
		{
			for (const auto& e : _dirty.errors)
			{
				std::printf("DB error: %s\n", e.c_str());
				++errors;
			}
		}

		void waitIdle()
		{
			int quiet = 0;
			while (quiet < 8)
			{
				uiProcess();
				quiet = (isScanning() || isLoading()) ? 0 : quiet + 1;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			uiProcess();
		}

		// the folder data sources that are this folder, however their path is spelled
		size_t foldersNamed(const fs::path& _folder)
		{
			std::vector<DataSourceNodePtr> sources;
			getDataSources(sources);

			size_t count = 0;
			for (const auto& ds : sources)
			{
				std::error_code ec;
				if (ds->type == SourceType::Folder && fs::equivalent(fs::u8path(ds->name), _folder, ec) && !ec)
					++count;
			}
			return count;
		}

		size_t sourceCount()
		{
			std::vector<DataSourceNodePtr> sources;
			getDataSources(sources);
			return sources.size();
		}

		size_t patchCount()
		{
			std::vector<DataSourceNodePtr> sources;
			getDataSources(sources);

			size_t count = 0;
			for (const auto& ds : sources)
			{
				if (ds->type == SourceType::File)
					count += ds->patches.size();
			}
			return count;
		}

		int errors = 0;
	};

	// F0 3E 10 <device> 10 00 <location> <data> <checksum> F7: the layout setHashFromMessages(7, 2) hashes
	std::vector<uint8_t> message(const uint8_t _location, const uint8_t _data)
	{
		return {0xf0, 0x3e, 0x10, 0x00, 0x10, 0x00, _location, _data, 0x40, 0xf7};
	}

	void write(const fs::path& _file, const std::vector<std::vector<uint8_t>>& _messages)
	{
		fs::create_directories(_file.parent_path());
		std::ofstream f(_file, std::ios::binary);
		for (const auto& m : _messages)
			f.write(reinterpret_cast<const char*>(m.data()), static_cast<std::streamsize>(m.size()));
	}

	// three patches: two in one file, one in a subfolder
	void makePresets(const fs::path& _folder)
	{
		write(_folder / "factory.syx", {message(1, 0x11), message(2, 0x22)});
		write(_folder / "sub" / "forum.syx", {message(3, 0x33)});
	}

	std::string own(const fs::path& _folder) { return _folder.string() + "/"; }

	void testRegistered(const fs::path& _root)
	{
		std::printf("== the folder is registered and its patches are listed\n");

		const auto presets = _root / "a" / "presets";
		makePresets(presets);

		{
			// control: the same database, whose product names no presets folder, finds nothing by itself
			TestDb db(_root / "a-control", {});
			db.waitIdle();
			check(db.foldersNamed(presets) == 0 && db.patchCount() == 0, "control: without an own presets folder nothing is registered");
		}

		TestDb db(_root / "a-settings", own(presets));
		db.waitIdle();
		check(db.errors == 0, "no database error");
		check(db.foldersNamed(presets) == 1, "the presets folder is one folder data source");
		check(db.patchCount() == 3, "its three patches are listed (" + std::to_string(db.patchCount()) + ")");
	}

	void testSecondLoad(const fs::path& _root)
	{
		std::printf("== a second load does not add it again\n");

		const auto presets = _root / "b" / "presets";
		makePresets(presets);
		const auto settings = _root / "b-settings";

		{
			TestDb db(settings, own(presets));
			db.waitIdle();
			check(db.foldersNamed(presets) == 1 && db.patchCount() == 3, "first load: one folder, three patches");
		}

		check(fs::exists(settings / "patchmanagerdb.cache"), "closing the database wrote its cache");
		check(fs::exists(settings / "patchmanagerdb.json"), "and the json that holds the folder");

		{
			TestDb db(settings, own(presets));
			db.waitIdle();
			check(db.foldersNamed(presets) == 1, "second load from the cache: still one folder");
			check(db.patchCount() == 3, "second load from the cache: still three patches (" + std::to_string(db.patchCount()) + ")");
		}

		fs::remove(settings / "patchmanagerdb.cache");

		{
			TestDb db(settings, own(presets));
			db.waitIdle();
			check(db.foldersNamed(presets) == 1, "load from the json alone: still one folder");
			check(db.patchCount() == 3, "load from the json alone: still three patches (" + std::to_string(db.patchCount()) + ")");
		}

		{
			// the folder named another way on this start: the registered one is that folder
			TestDb db(settings, (presets / ".." / "presets").string() + "//");
			db.waitIdle();
			check(db.foldersNamed(presets) == 1 && db.patchCount() == 3, "another spelling of the path on a later start: still one folder, three patches");
		}
	}

	void testNothingToAdd(const fs::path& _root)
	{
		std::printf("== a missing or empty folder adds nothing\n");

		auto expectNothing = [&](const std::string& _label, const fs::path& _folder)
		{
			const auto settings = _root / ("c-settings-" + _label);
			{
				TestDb db(settings, own(_folder));
				db.waitIdle();
				check(db.sourceCount() == 0 && db.patchCount() == 0, _label + ": no data source");
			}
			check(!fs::exists(settings / "patchmanagerdb.json"), _label + ": no json written");
		};

		expectNothing("missing", _root / "c" / "no-such-folder");

		fs::create_directories(_root / "c" / "empty");
		expectNothing("empty", _root / "c" / "empty");

		fs::create_directories(_root / "c" / "bookkeeping");
		std::ofstream(_root / "c" / "bookkeeping" / ".DS_Store") << "x";
		expectNothing("only a file manager's bookkeeping", _root / "c" / "bookkeeping");

		fs::create_directories(_root / "c" / "folders" / "inner");
		expectNothing("only empty subfolders", _root / "c" / "folders");

		// control: one file in the same empty folder is what makes the difference
		write(_root / "c" / "empty" / "one.syx", {message(1, 0x11)});
		TestDb db(_root / "c-settings-control", own(_root / "c" / "empty"));
		db.waitIdle();
		check(db.foldersNamed(_root / "c" / "empty") == 1 && db.patchCount() == 1, "control: the folder with one file is registered");
	}

	void testAlreadyRegistered(const fs::path& _root)
	{
		std::printf("== a folder registered already is not added again\n");

		const auto presets = _root / "d" / "presets";
		makePresets(presets);

		auto registerBefore = [&](const std::string& _label, const std::string& _spelling)
		{
			const auto settings = _root / ("d-settings-" + _label);
			{
				TestDb db(settings, {});

				DataSource ds;
				ds.type = SourceType::Folder;
				ds.origin = DataSourceOrigin::Manual;
				ds.name = _spelling;
				db.addDataSource(ds);
				db.waitIdle();
				check(db.foldersNamed(presets) == 1 && db.patchCount() == 3, _label + ": registered by the user, three patches");
			}

			TestDb db(settings, own(presets));
			db.waitIdle();
			check(db.foldersNamed(presets) == 1, _label + ": still one folder data source");
			check(db.patchCount() == 3, _label + ": still three patches (" + std::to_string(db.patchCount()) + ")");
			check(db.errors == 0, _label + ": no database error");
		};

		registerBefore("the same path", presets.string());
		registerBefore("a trailing separator", presets.string() + "/");
		registerBefore("dot-dot in the path", (presets / ".." / "presets").string());

		std::error_code ec;
		fs::create_directory_symlink(presets, _root / "d" / "link", ec);
		if (!ec)
			registerBefore("a symbolic link to it", (_root / "d" / "link").string());
		else
			check(false, "could not create the symbolic link");

		// control: the registration this protects is not there without the user's: the other folder is not ours
		const auto other = _root / "d" / "other";
		makePresets(other);
		TestDb db(_root / "d-settings-control", own(presets));
		DataSource ds;
		ds.type = SourceType::Folder;
		ds.origin = DataSourceOrigin::Manual;
		ds.name = other.string();
		db.addDataSource(ds);
		db.waitIdle();
		check(db.foldersNamed(presets) == 1 && db.foldersNamed(other) == 1 && db.patchCount() == 6,
			"control: another registered folder does not stop ours being added");
	}
}

int main()
{
	const auto root = fs::temp_directory_path() / ("pulpOwnPresetsFolderTest-" + std::to_string(::getpid()));
	fs::create_directories(root);

	testRegistered(root);
	testSecondLoad(root);
	testNothingToAdd(root);
	testAlreadyRegistered(root);

	std::error_code ec;
	fs::remove_all(root, ec);

	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
