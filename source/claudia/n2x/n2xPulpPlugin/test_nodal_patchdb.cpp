// The original's patch database (gearmulator jucePluginLib/patchdb plus the n2x
// patch data logic), built without framework, on scratch folders:
//
// - the reference empty cache the original writes on a first run (80 bytes) loads
//   as an empty DB and survives a close unchanged
// - a Folder source with nested folders, tags, 32-bit ARGB colours, favourites,
//   renames, a user bank and a MIDI bank survive a close and reload, through the
//   cache and through the json alone, as the same state
// - the json uses the framework's JSON type's layout (CRLF, two-space indent, 64-bit integer
//   colours, \u escapes)
// - two instances open on one settings dir at once leave readable files
// - patch keys round-trip through their string form
// - the upstream PatchManager (activation, prev/next with wrap, the per-part
//   state chunk) runs without framework, driven by its owner's processPending()
//
// Byte compatibility with the original build and with the installed original is
// measured by the product fork's tools/pulp/patchdb-parity; this test keeps the
// Pulp build of the same code honest on every run.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "baseLib/json.h"
#include "jucePluginLib/patchdb/datasource.h"
#include "jucePluginLib/patchdb/db.h"
#include "jucePluginLib/patchdb/patch.h"
#include "jucePluginLib/patchdb/patchmodifications.h"
#include "jucePluginLib/patchmanager/patchmanager.h"
#include "n2xJucePlugin/n2xPatchDbLogic.h"
#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xstate.h"

namespace fs = std::filesystem;
using namespace pluginLib::patchDB;

namespace
{
	int g_failures = 0;

#define CHECK(_cond) do { if(!(_cond)) { std::cerr << "FAIL " << __LINE__ << ": " #_cond "\n"; ++g_failures; } } while(0)

	// The 80-byte cache the original writes when it closes an empty database:
	// Pmpm v5 holding empty PmDs, PmTs, PmTC and PMds chunks.
	const std::vector<uint8_t> g_referenceEmptyCache = {
		'P','m','p','m', 5,0,0,0, 68,0,0,0,
		'P','m','D','s', 1,0,0,0, 8,0,0,0, 0,0,0,0, 0,0,0,0,
		'P','m','T','s', 1,0,0,0, 4,0,0,0, 0,0,0,0,
		'P','m','T','C', 1,0,0,0, 4,0,0,0, 0,0,0,0,
		'P','M','d','s', 1,0,0,0, 4,0,0,0, 0,0,0,0,
	};

	class N2xDb final : public DB
	{
	public:
		explicit N2xDb(const std::string& _dir) : DB(_dir) { startLoaderThread(); }
		~N2xDb() override { stopLoaderThread(); }

		bool requestPatchForPart(Data&, uint32_t, uint64_t) override { return false; }
		bool loadRomData(DataList&, uint32_t, uint32_t) override { return false; }
		PatchPtr initializePatch(Data&& _sysex, const std::string& _name) override
		{
			return n2xJucePlugin::patchDbLogic::initializePatch(std::move(_sysex), _name);
		}
		Data applyModifications(const PatchPtr& _patch, const pluginLib::FileType& _type, pluginLib::ExportType _export) const override
		{
			return n2xJucePlugin::patchDbLogic::applyModifications(_patch, _type, _export);
		}
		void processDirty(const Dirty& _dirty) override
		{
			for (const auto& e : _dirty.errors)
			{
				std::cerr << "DB error: " << e << '\n';
				++errors;
			}
		}

		void waitIdle()
		{
			int quiet = 0;
			while(quiet < 5)
			{
				uiProcess();
				quiet = (isScanning() || isLoading()) ? 0 : quiet + 1;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			uiProcess();
		}

		int errors = 0;
	};

	std::vector<uint8_t> readAll(const fs::path& _p)
	{
		std::ifstream f(_p, std::ios::binary);
		return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
	}

	void writeAll(const fs::path& _p, const std::vector<uint8_t>& _d)
	{
		fs::create_directories(_p.parent_path());
		std::ofstream f(_p, std::ios::binary);
		f.write(reinterpret_cast<const char*>(_d.data()), static_cast<std::streamsize>(_d.size()));
	}

	std::vector<uint8_t> single(uint8_t _program, uint8_t _voiceMode, uint8_t _unison, uint8_t _distortion, const char* _name)
	{
		n2x::State::SingleDump d{};
		n2x::State::createDefaultSingle(d, _program, n2x::SysexByte::SingleDumpBankA);
		n2x::State::changeSingleParameter(d, n2x::SingleParam::VoiceMode, _voiceMode);
		n2x::State::changeSingleParameter(d, n2x::SingleParam::Unison, _unison);
		n2x::State::changeSingleParameter(d, n2x::SingleParam::Distortion, _distortion);
		std::vector<uint8_t> out(d.begin(), d.begin() + n2x::g_singleDumpSize);
		if(_name)
		{
			out.pop_back();
			std::string n(_name);
			n.resize(n2x::g_nameLength, ' ');
			out.insert(out.end(), n.begin(), n.end());
			out.push_back(0xf7);
		}
		return out;
	}

	void writePresets(const fs::path& _dir)
	{
		std::vector<uint8_t> bank;
		const struct { uint8_t vm, un, dist; const char* name; } defs[] = {
			{2, 0, 0, "Poly Pad"}, {1, 1, 1, "Sync Lead"}, {0, 0, 2 | 16, nullptr}, {2, 1, 0, "Unison Bs"},
			{2, 0, 16, "Dist Keys"}, {0, 1, 3, "Mono Saw"},
		};
		uint8_t prog = 0;
		for (const auto& d : defs)
		{
			const auto s = single(prog++, d.vm, d.un, d.dist, d.name);
			bank.insert(bank.end(), s.begin(), s.end());
		}
		writeAll(_dir / "bankA.syx", bank);
		writeAll(_dir / "sub" / "one.syx", single(42, 2, 0, 0, nullptr));
		n2x::State::MultiDump m{};
		n2x::State::createDefaultMulti(m, n2x::SysexByte::MultiDumpBankA);
		writeAll(_dir / "sub" / "perf.syx", std::vector<uint8_t>(m.begin(), m.begin() + n2x::g_multiDumpSize));
		writeAll(_dir / "README.txt", std::vector<uint8_t>{'n', 'o', 't', ' ', 's', 'y', 's', 'e', 'x'});
	}

	std::string state(N2xDb& _db, const std::string& _root)
	{
		std::vector<DataSourceNodePtr> sources;
		_db.getDataSources(sources);
		std::sort(sources.begin(), sources.end(), [](const auto& _a, const auto& _b) { return *_a < *_b; });

		std::stringstream ss;
		for (const auto& ds : sources)
		{
			auto name = ds->name;
			if(name.compare(0, _root.size(), _root) == 0)
				name = "<root>" + name.substr(_root.size());
			ss << toString(ds->type) << ' ' << static_cast<int>(ds->origin) << ' ' << name << " midi=" << static_cast<int>(ds->midiBankNumber) << '\n';

			std::vector<PatchPtr> patches(ds->patches.begin(), ds->patches.end());
			std::sort(patches.begin(), patches.end(), [](const auto& _a, const auto& _b) { return _a->program < _b->program; });
			for (const auto& p : patches)
			{
				ss << "  " << p->program << ' ' << p->getName() << ' ' << PatchKey(*p).toString(false);
				for (auto t = static_cast<int>(TagType::Category); t < static_cast<int>(TagType::Count); ++t)
				{
					std::vector<std::string> tags(p->getTags(static_cast<TagType>(t)).getAdded().begin(), p->getTags(static_cast<TagType>(t)).getAdded().end());
					std::sort(tags.begin(), tags.end());
					for (const auto& tag : tags)
						ss << ' ' << toString(static_cast<TagType>(t)) << ':' << tag;
				}
				ss << '\n';
			}
		}
		for (auto t = static_cast<int>(TagType::Category); t < static_cast<int>(TagType::Count); ++t)
		{
			std::set<Tag> tags;
			_db.getTags(static_cast<TagType>(t), tags);
			for (const auto& tag : tags)
				ss << "tag " << toString(static_cast<TagType>(t)) << ':' << tag << " colour=" << _db.getTagColor(static_cast<TagType>(t), tag) << '\n';
		}
		return ss.str();
	}

	std::vector<PatchPtr> filePatches(N2xDb& _db)
	{
		std::vector<DataSourceNodePtr> sources;
		_db.getDataSources(sources);
		std::sort(sources.begin(), sources.end(), [](const auto& _a, const auto& _b) { return *_a < *_b; });
		std::vector<PatchPtr> all;
		for (const auto& ds : sources)
		{
			if(ds->type != SourceType::File)
				continue;
			std::vector<PatchPtr> p(ds->patches.begin(), ds->patches.end());
			std::sort(p.begin(), p.end(), [](const auto& _a, const auto& _b) { return _a->program < _b->program; });
			all.insert(all.end(), p.begin(), p.end());
		}
		return all;
	}

	void testReferenceCache(const fs::path& _scratch)
	{
		const auto dir = _scratch / "reference";
		fs::remove_all(dir);
		writeAll(dir / "patchmanagerdb.cache", g_referenceEmptyCache);
		{
			N2xDb db(dir.string());
			db.waitIdle();
			std::vector<DataSourceNodePtr> sources;
			db.getDataSources(sources);
			CHECK(sources.empty());
			CHECK(state(db, "").empty());
			CHECK(db.errors == 0);
		}
		CHECK(readAll(dir / "patchmanagerdb.cache") == g_referenceEmptyCache);
		CHECK(!fs::exists(dir / "patchmanagerdb.json"));
	}

	void testFirstRunWritesReferenceCache(const fs::path& _scratch)
	{
		// a first run with nothing on disk and no edits leaves the same 80 bytes the original leaves
		const auto dir = _scratch / "firstrun";
		fs::remove_all(dir);
		{
			N2xDb db(dir.string());
			db.waitIdle();
		}
		CHECK(readAll(dir / "patchmanagerdb.cache") == g_referenceEmptyCache);
	}

	std::string jsonText(const fs::path& _p)
	{
		const auto d = readAll(_p);
		return {d.begin(), d.end()};
	}

	void testScenario(const fs::path& _scratch)
	{
		const auto root = _scratch / "scenario";
		fs::remove_all(root);
		const auto presets = root / "presets";
		const auto settings = root / "patchmanager";
		writePresets(presets);

		std::string written;
		{
			N2xDb db(settings.string());
			db.waitIdle();

			DataSource folder;
			folder.type = SourceType::Folder;
			folder.origin = DataSourceOrigin::Manual;
			folder.name = presets.string();
			db.addDataSource(folder);
			db.waitIdle();

			const auto patches = filePatches(db);
			CHECK(patches.size() == 8);	// 6 singles in bankA, one single and one multi in sub/
			if(patches.size() < 6)
				return;

			db.addTag(TagType::Category, "Bass");
			db.addTag(TagType::Category, "Quote \" and \\ back\xc3\xbc");
			db.addTag(TagType::Favourites, "Favourites");
			db.waitIdle();
			db.setTagColor(TagType::Category, "Bass", 0xffff0000);
			db.setTagColor(TagType::Tag, "Poly", 0x7f00ff00);
			db.waitIdle();

			TypedTags bass;
			bass.add(TagType::Category, "Bass");
			db.modifyTags({patches[0], patches[3]}, bass);
			TypedTags fav;
			fav.add(TagType::Favourites, "Favourites");
			db.modifyTags({patches[1]}, fav);
			TypedTags noPoly;
			noPoly.addRemoved(TagType::Tag, "Poly");
			db.modifyTags({patches[0]}, noPoly);
			db.waitIdle();
			db.renamePatch(patches[2], "Renamed \xe2\x82\xac");
			db.waitIdle();

			DataSource user;
			user.type = SourceType::LocalStorage;
			user.origin = DataSourceOrigin::Manual;
			user.name = "My Bank #1";
			auto userDs = db.addDataSource(user);
			db.waitIdle();
			db.copyPatchesTo(userDs, {patches[4], patches[5]});
			db.waitIdle();

			std::vector<DataSourceNodePtr> sources;
			db.getDataSources(sources);
			for (const auto& ds : sources)
				if(ds->type == SourceType::File && ds->name == (presets / "bankA.syx").string())
					db.setDataSourceMidiBankNumber(ds, 5);
			db.waitIdle();

			written = state(db, root.string());
			CHECK(db.errors == 0);

			// derived n2x tags and names
			CHECK(patches[0]->name == "Poly Pad  ");	// the ten name bytes, padding included, as the original shows them
			CHECK(patches[1]->getTags(TagType::Tag).containsAdded("Sync"));
			CHECK(patches[1]->getTags(TagType::Tag).containsAdded("Legato"));
			CHECK(patches[2]->getTags(TagType::Tag).containsAdded("RingMod"));
			CHECK(patches[2]->getTags(TagType::Tag).containsAdded("Distortion"));
			CHECK(patches[0]->getTags(TagType::CustomA).containsAdded("Program"));
		}

		// files where the original keeps them
		CHECK(fs::exists(settings / "patchmanagerdb.json"));
		CHECK(fs::exists(settings / "patchmanagerdb.cache"));
		CHECK(fs::exists(settings / "My_Bank__1.syx"));
		CHECK(fs::exists(presets / "bankA.syx.json"));
		CHECK(!fs::exists(presets / "sub" / "one.syx.json"));	// no modifications, no sidecar
		for (const auto& e : fs::directory_iterator(settings))
			CHECK(e.path().filename().string().find("_tmp_") == std::string::npos);

		// The framework's JSON type layout
		const auto json = jsonText(settings / "patchmanagerdb.json");
		CHECK(json.rfind("{\r\n  \"datasources\": [\r\n    {\r\n      \"type\": \"folder\",\r\n", 0) == 0);
		CHECK(json.find("\"Bass\": 4294901760") != std::string::npos);	// 0xffff0000 as a 64-bit integer
		CHECK(json.find("\"Quote \\\" and \\\\ back\\u00fc\"") != std::string::npos);
		CHECK(json.find('\n') == json.find("\r\n") + 1);
		const auto sidecar = jsonText(presets / "bankA.syx.json");
		CHECK(sidecar.find("\"name\": \"Renamed \\u20ac\"") != std::string::npos);
		CHECK(sidecar.find("\"removed\": [\r\n") != std::string::npos);

		baseLib::json::Value parsed;
		CHECK(baseLib::json::parse(parsed, json));
		CHECK(baseLib::json::toString(parsed) == json);	// re-emits byte-identically

		// reload through the cache, then through the json alone
		{
			N2xDb db(settings.string());
			db.waitIdle();
			CHECK(state(db, root.string()) == written);
		}
		fs::remove(settings / "patchmanagerdb.cache");
		{
			N2xDb db(settings.string());
			db.waitIdle();
			CHECK(state(db, root.string()) == written);
		}
		CHECK(fs::exists(settings / "patchmanagerdb.cache"));	// rebuilt on close

		// two instances at once on the same files
		{
			N2xDb a(settings.string());
			N2xDb b(settings.string());
			a.waitIdle();
			b.waitIdle();
			a.addTag(TagType::Tag, "from-a");
			b.addTag(TagType::Tag, "from-b");
			a.waitIdle();
			b.waitIdle();
		}
		{
			baseLib::json::Value v;
			CHECK(baseLib::json::parseFile(v, (settings / "patchmanagerdb.json").string()));
			N2xDb db(settings.string());
			db.waitIdle();
			std::set<Tag> tags;
			db.getTags(TagType::Tag, tags);
			CHECK(tags.count("from-a") + tags.count("from-b") >= 1);	// the last writer wins, as in the original
			CHECK(filePatches(db).size() == 8);
		}
		for (const auto& e : fs::directory_iterator(settings))
			CHECK(e.path().filename().string().find("_tmp_") == std::string::npos);

		// patch keys
		{
			N2xDb db(settings.string());
			db.waitIdle();
			for (const auto& p : filePatches(db))
			{
				const auto key = PatchKey(*p);
				const auto parsed = PatchKey::fromString(key.toString(true));
				CHECK(parsed == key);
				CHECK(parsed.toString(true) == key.toString(true));
			}
		}
	}

	// The upstream patch manager as the browser uses it: activation of a patch for a part, prev/next through the
	// search it was activated from (wrapping), and the per-instance state that restores it.
	class NodalPatchManager final : public pluginLib::patchManager::PatchManager
	{
	public:
		explicit NodalPatchManager(const std::string& _dir) : PatchManager(_dir)
		{
			setPendingNotifier([this] { ++notified; });
			startLoaderThread();
		}
		~NodalPatchManager() override
		{
			shutdown();
			stopLoaderThread();
		}

		uint32_t getCurrentPart() const override { return 0; }
		bool activatePatch(const PatchPtr& _patch, uint32_t _part) override
		{
			activated.emplace_back(_part, _patch->getName());
			return true;
		}
		bool requestPatchForPart(Data&, uint32_t, uint64_t) override { return false; }
		bool loadRomData(DataList&, uint32_t, uint32_t) override { return false; }
		PatchPtr initializePatch(Data&& _sysex, const std::string& _name) override
		{
			return n2xJucePlugin::patchDbLogic::initializePatch(std::move(_sysex), _name);
		}
		Data applyModifications(const PatchPtr& _patch, const pluginLib::FileType& _type, pluginLib::ExportType _export) const override
		{
			return n2xJucePlugin::patchDbLogic::applyModifications(_patch, _type, _export);
		}

		void pump()
		{
			int quiet = 0;
			while(quiet < 5)
			{
				processPending();
				quiet = (isScanning() || isLoading()) ? 0 : quiet + 1;
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			processPending();
		}

		SearchHandle searchSource(const std::string& _name)
		{
			std::vector<DataSourceNodePtr> sources;
			getDataSources(sources);
			for (const auto& ds : sources)
			{
				if(ds->name != _name)
					continue;
				SearchRequest r;
				r.sourceNode = ds;
				const auto h = search(std::move(r));
				pump();
				return h;
			}
			return g_invalidSearchHandle;
		}

		void runOnLoader(std::function<void()>&& _func) { runOnLoaderThread(std::move(_func)); }

		std::vector<std::pair<uint32_t, std::string>> activated;
		int notified = 0;
	};

	void testPatchManager(const fs::path& _scratch)
	{
		const auto root = _scratch / "patchmanager";
		fs::remove_all(root);
		const auto presets = root / "presets";
		writePresets(presets);
		const auto bank = (presets / "bankA.syx").string();

		std::vector<uint8_t> perInstance;
		{
			NodalPatchManager pm((root / "db").string());
			pm.pump();
			DataSource folder;
			folder.type = SourceType::Folder;
			folder.origin = DataSourceOrigin::Manual;
			folder.name = presets.string();
			pm.addDataSource(folder);
			pm.pump();

			const auto handle = pm.searchSource(bank);
			const auto search = pm.getSearch(handle);
			CHECK(search && search->state == SearchState::Completed);
			if(!search)
				return;
			std::vector<PatchPtr> patches(search->results.begin(), search->results.end());
			pluginLib::patchManager::sortPatches(patches, search->getSourceType());
			CHECK(patches.size() == 6);
			if(patches.size() != 6)
				return;

			CHECK(pm.setSelectedPatch(0, patches[4], handle));
			CHECK(pm.selectNextPreset(0));
			CHECK(pm.selectNextPreset(0));	// wraps from the last to the first
			CHECK(pm.selectPrevPreset(0));	// and back
			const std::vector<std::pair<uint32_t, std::string>> expected = {
				{0, patches[4]->getName()}, {0, patches[5]->getName()}, {0, patches[0]->getName()}, {0, patches[5]->getName()}};
			CHECK(pm.activated == expected);
			CHECK(pm.getState().getPatch(0) == PatchKey(*patches[5]));

			pm.getPerInstanceConfig(perInstance);
			CHECK(!perInstance.empty());
		}
		{
			// the state of another instance restores the part's patch once the database has loaded
			NodalPatchManager pm((root / "db").string());
			const auto before = pm.notified;
			pm.setPerInstanceConfig(perInstance);
			CHECK(pm.notified > before);	// the owner is told to run processPending()
			pm.pump();
			const auto key = pm.getState().getPatch(0);
			CHECK(key.isValid());
			CHECK(key.source && key.source->name == bank && key.program == 5);
			CHECK(pm.activated.empty());	// restoring shows the patch, it does not send it
		}
		{
			// loading is not finished while a loader job is still running, even with none queued behind it: the
			// running job may be the load itself, and a state restored then would not find its data sources
			NodalPatchManager pm((root / "db").string());
			std::mutex mutex;
			std::condition_variable cv;
			bool started = false;
			bool release = false;
			pm.runOnLoader([&]
			{
				std::unique_lock lock(mutex);
				started = true;
				cv.notify_all();
				cv.wait(lock, [&] { return release; });
			});
			{
				std::unique_lock lock(mutex);
				cv.wait(lock, [&] { return started; });	// the load ran first, this job is running, nothing is queued
			}
			pm.processPending();
			CHECK(pm.isLoading());
			{
				std::scoped_lock lock(mutex);
				release = true;
			}
			cv.notify_all();
			pm.pump();
			CHECK(!pm.isLoading());
		}
	}
}

int main(int _argc, char** _argv)
{
	fs::path scratch;
	for (int i = 1; i + 1 < _argc; ++i)
		if(std::strcmp(_argv[i], "--scratch") == 0)
			scratch = _argv[i + 1];
	if(scratch.empty())
	{
		std::cerr << "usage: " << _argv[0] << " --scratch <dir>\n";
		return 2;
	}

	testReferenceCache(scratch);
	testFirstRunWritesReferenceCache(scratch);
	testScenario(scratch);
	testPatchManager(scratch);

	std::cout << (g_failures ? "FAIL" : "PASS") << " (" << g_failures << " failure(s))\n";
	return g_failures ? 1 : 0;
}
