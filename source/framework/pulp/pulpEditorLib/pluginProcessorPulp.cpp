// The Pulp build's half of jucePluginEditorLib::Processor (shadow pluginProcessor.h); the other half is
// upstream pluginProcessorCommon.cpp. What the framework half does that this one does not:
// - no MCP server: getMcpServer() is null and setMcpServerEnabled() does nothing, the setting stays in the
//   settings file for the original build;
// - no pluginPath_<format> keys: the Pulp lane shares the original's settings file, and writing its own
//   binary there would replace the original's entry;
// - no editor window: the format adapter's view asks for getOrCreateEditorState().
//
// What the plug-in writes. While the Pulp build is a test product beside the original
// (GM_PULP_SHARE_ORIGINAL_SETTINGS off, the default) everything it writes, the settings file, the patch
// database and the MIDI learn and MIDI matrix presets, goes to a folder of its own beside the original's data
// folder (".../NodalRed2x.pulp/", getUserDataFolder), in the same layout and format. ROMs and skins are still
// read from the original's folder. It moves nothing either: no pre-EMU-165 settings file and no old patch
// database are migrated, since either would move or delete the original's files. A shipping build turns the
// switch on and then reads, writes and migrates exactly the original's files, after keeping a copy of them once
// (userDataBackup::backupOnce).

#include "jucePluginEditorLib/pluginProcessor.h"

#include "configPulp.h"
#include "legacyConfig.h"
#include "userDataBackup.h"

#include "jucePluginEditorLib/pluginEditorState.h"

#include "jucePluginEditorLib/patchmanager/patchmanager.h"

#include "baseLib/filesystem.h"

#include <cassert>
#include <filesystem>
#include <system_error>

#ifndef GM_PULP_SHARE_ORIGINAL_SETTINGS
#define GM_PULP_SHARE_ORIGINAL_SETTINGS 0
#endif

namespace jucePluginEditorLib
{
	Processor::Processor(const BusesProperties& _busesProperties, const LegacyConfigOptions& _configOptions, const pluginLib::Processor::Properties& _properties)
		: pluginLib::Processor(_busesProperties, _properties)
		, m_configOptions(_configOptions)
		, m_config(createConfigPulp(initConfigFile(_configOptions)))
	{
		initFromConfig();
	}

	Processor::LegacyConfigOptions Processor::legacyConfigOptions(const char* _appName)
	{
		return legacyConfig::optionsFor(_appName);
	}

	Processor::~Processor()
	{
		assert(!m_editorState && "call destroyEditorState in destructor of derived class");
		assert(!m_patchManager && "call destroyPatchManager in destructor of derived class");
	}

	std::string Processor::getLegacyConfigFolder() const
	{
		if(!GM_PULP_SHARE_ORIGINAL_SETTINGS || m_configOptions.applicationName.empty())
			return {};
		return std::filesystem::path(legacyConfig::defaultFile(m_configOptions)).parent_path().string();
	}

	std::string Processor::getUserDataFolder(const bool _useFxFolder) const
	{
		const auto dataFolder = getDataFolder(_useFxFolder);
		return GM_PULP_SHARE_ORIGINAL_SETTINGS ? dataFolder : legacyConfig::testProductFolder(dataFolder);
	}

	PluginEditorState& Processor::getOrCreateEditorState()
	{
		if(!m_editorState)
		{
			m_editorState.reset(createEditorState());
			if(!m_editorStateData.empty())
				m_editorState->setPerInstanceConfig(m_editorStateData);
		}
		return *m_editorState;
	}

	void Processor::setMcpServerEnabled(bool)
	{
	}

	std::string Processor::initConfigFile(const LegacyConfigOptions& _o) const
	{
		if(!GM_PULP_SHARE_ORIGINAL_SETTINGS)
			return getConfigFile(false);	// in the test product's own folder (getUserDataFolder)

		// the original's files as they were, once, before this build first writes or migrates any of them
		userDataBackup::backupOnce(getDataFolder(false));

		const std::string newFile = getConfigFile(false);

		if(_o.applicationName.empty())
			return newFile;

		return legacyConfig::migrate(legacyConfig::defaultFile(_o), newFile);
	}
}
