// Where a test-product build writes: everything under its own ".pulp" folder, nothing under the original's
// data folder. A processor routes the folders the way pluginProcessorPulp.cpp does (getUserDataFolder over
// legacyConfig::testProductFolder); the data folders live under a temporary TUS_DATA_FOLDER. It then writes
// what a session writes: the settings file, a MIDI learn preset, a MIDI matrix preset and a patch manager
// file, and lists the original's folder, which must hold no file afterwards (the processor itself creates
// its empty roms/ folder there). Exit 0 on success; every failure is printed.

#include "configPulp.h"
#include "legacyConfig.h"

#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/processor.h"
#include "jucePluginLib/midiLearnManager.h"
#include "jucePluginLib/midiLearnPreset.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#ifndef GM_PULP_HAS_XML_PROPERTIES
#define GM_PULP_HAS_XML_PROPERTIES 0
#endif

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		if (!_ok)
		{
			++g_failures;
			std::printf("FAIL %s\n", _what.c_str());
		}
	}

	bool startsWith(const std::string& _s, const std::string& _prefix) { return _s.rfind(_prefix, 0) == 0; }

	class TestProcessor final : public pluginLib::Processor
	{
	public:
		TestProcessor() : Processor(BusesProperties().withOutput("Out", pluginLib::stereoBus(), true),
			Properties{"PulpUserDataTest", "The Usual Suspects", true, true, false, false, "PuDt", "", {}})
		{
		}
		std::string getUserDataFolder(const bool _useFxFolder) const override
		{
			return jucePluginEditorLib::legacyConfig::testProductFolder(getDataFolder(_useFxFolder));
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new pluginLib::DummyDevice({}); }	// 2.2.27's createDevice() checks the device it gets
		pluginLib::Controller* createController() override { return nullptr; }
	};
}

int main()
{
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpUserDataTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);

	{
		TestProcessor p;
		const auto original = p.getDataFolder();
		const auto own = p.getUserDataFolder(false);
		std::printf("original data folder: %s\nown folder: %s\n", original.c_str(), own.c_str());
		check(startsWith(original, root.string()), "the data folder is under TUS_DATA_FOLDER");
		check(own != original && startsWith(own, original.substr(0, original.size() - 1) + ".pulp/"), "the own folder is the .pulp sibling");

		check(startsWith(p.getConfigFile(), own), "settings file in the own folder: " + p.getConfigFile());
		check(startsWith(p.getConfigFolder(), own), "config folder in the own folder: " + p.getConfigFolder());
		check(startsWith(p.getPatchManagerDataFolder(), own), "patch manager folder in the own folder: " + p.getPatchManagerDataFolder());
		check(startsWith(p.getMidiLearnFolder(), own), "MIDI learn folder in the own folder: " + p.getMidiLearnFolder());
		check(startsWith(p.getPublicRomFolder(), original), "ROMs still read from the original's folder");

		// what a session writes
		{
			auto config = jucePluginEditorLib::createConfigPulp(p.getConfigFile());
			config->setValue("scale", 150.0);
#if GM_PULP_HAS_XML_PROPERTIES
			check(config->saveIfNeeded(), "settings saved");
#else
			std::printf("no XmlPropertiesFile in this build: the settings file is not written\n");
#endif
		}
		{
			pluginLib::MidiLearnManager m(p.getMidiLearnFolder());
			check(m.savePreset("__default", pluginLib::MidiLearnPreset("__default")), "MIDI learn preset saved");
		}
		{
			const auto matrix = p.getConfigFolder() + "test.mmcfg";	// settingsMidi.cpp's MIDI matrix presets
			std::ofstream(matrix) << "x";
			check(fs::is_regular_file(matrix), "MIDI matrix preset written");
		}
		{
			const auto pm = p.getPatchManagerDataFolder();
			fs::create_directories(pm);
			std::ofstream(pm + "patchmanager.json") << "{}";
			check(fs::is_regular_file(pm + "patchmanager.json"), "patch manager file written");
		}

		// the original's folder holds no file
		int files = 0;
		std::error_code ec;
		for (auto it = fs::recursive_directory_iterator(original, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
		{
			if (it->is_regular_file())
			{
				++files;
				std::printf("FAIL written under the original's folder: %s\n", it->path().string().c_str());
			}
		}
		check(files == 0, "nothing written under the original's folder");

		// control for the listing: the own folder does hold the files
		int ownFiles = 0;
		for (auto it = fs::recursive_directory_iterator(own, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
			if (it->is_regular_file())
				++ownFiles;
		check(ownFiles >= (GM_PULP_HAS_XML_PROPERTIES ? 4 : 3), "the listing sees the files in the own folder (" + std::to_string(ownFiles) + ")");
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "ok");
	return g_failures ? 1 : 0;
}
