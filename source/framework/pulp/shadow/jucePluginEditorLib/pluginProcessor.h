#pragma once

// Pulp build: replaces source/framework/framework/jucePluginEditorLib/pluginProcessor.h.
//
// The editor processor without the original framework's settings file, editor window and MCP server. Every other member
// keeps its upstream name and signature, so the products' processors and the upstream files that use it
// compile unchanged. pluginProcessorCommon.cpp (upstream, shared with the original build) implements the
// frontend-free members; pulpEditorLib/pluginProcessorPulp.cpp the rest. The settings file is a Config
// over Pulp's XmlPropertiesFile (pulpEditorLib/configPulp.h), the same file the original build uses.

#include "jucePluginLib/processor.h"

#include "config.h"

#include "baseLib/event.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mcpServer { class McpPluginServer; }

namespace jucePluginEditorLib
{
	class PluginEditorState;

	namespace patchManager
	{
		class PatchManager;
	}

	class Processor : public pluginLib::Processor
	{
	public:
		// What legacyConfigOptions() describes: where a product's settings file lived before it moved into the data
		// folder (EMU-165). The fields of the original build's file options it sets, as text
		struct LegacyConfigOptions
		{
			std::string applicationName;
			std::string filenameSuffix;
			std::string folderName;
			std::string osxLibrarySubFolder;
		};
		// the original build's name for what a product passes (the framework's PropertiesFile type's Options there)
		using ConfigOptions = LegacyConfigOptions;

		Processor(const BusesProperties& _busesProperties, const LegacyConfigOptions& _configOptions, const pluginLib::Processor::Properties& _properties);
		~Processor() override;

		// The config file options of a product from before its config moved into the data folder. Only the migration
		// of that old file reads them (EMU-165), a new product passes {}
		static LegacyConfigOptions legacyConfigOptions(const char* _appName);

		// TUS_PLUGIN_ENTRY calls this right after construction. createController() is virtual, so the base constructor
		// cannot create the controller
		void finishConstruction();

		const LegacyConfigOptions& getConfigOptions() const { return m_configOptions; }
		// the folder of the config file before EMU-165 (legacyConfigOptions), empty if the product never had one. The
		// patch manager migrates its old database from there
		std::string getLegacyConfigFolder() const;
		Config& getConfig() { return *m_config; }
		// where this build writes: its own folder while it is a test product (pluginProcessorPulp.cpp)
		std::string getUserDataFolder(bool _useFxFolder = false) const override;

		bool setLatencyBlocks(uint32_t _blocks) override;

		virtual PluginEditorState* createEditorState() = 0;
		void destroyEditorState();
		PluginEditorState* getEditorState() const { return m_editorState.get(); }
		// the editor state, created when the first editor opens (the original build's createEditor())
		PluginEditorState& getOrCreateEditorState();

		// exists from construction on, whether an editor is ever opened or not
		patchManager::PatchManager* getPatchManager() const { return m_patchManager.get(); }

		void saveChunkData(baseLib::BinaryStream& s) override;
		bool loadCustomData(const std::vector<uint8_t>& _sourceBuffer) override;
		void loadChunkData(baseLib::ChunkReader& _cr) override;

		// no MCP server in the Pulp build: always null, and enabling it only records the setting
		mcpServer::McpPluginServer* getMcpServer() const { return nullptr; }
		void startMcpServer() {}
		void stopMcpServer() {}
		void setMcpServerEnabled(bool _enabled);

	protected:
		// the latency in blocks until the user picked another one
		virtual uint32_t getDefaultLatencyBlocks() { return getPlugin().getLatencyBlocks(); }

		// call from the constructor of the derived class, once the controller exists. Takes ownership
		void setPatchManager(patchManager::PatchManager* _patchManager);

		// call from the destructor of the derived class: after destroyEditorState(), before the controller goes
		void destroyPatchManager();

	private:
		// the constructor's settings from the config file: global skin variables and the resampler mode
		void initFromConfig();

		// keeps the global scope of the skin variables in the config file
		void loadGlobalSkinVariables();

		void migratePatchManagerState(const std::vector<uint8_t>& _editorStateData) const;

		std::string initConfigFile(const LegacyConfigOptions& _o) const;

		std::unique_ptr<PluginEditorState> m_editorState;
		std::unique_ptr<patchManager::PatchManager> m_patchManager;

		LegacyConfigOptions m_configOptions;
		std::unique_ptr<Config> m_config;
		baseLib::EventListener<std::string, pluginLib::SkinVariables::Scope> m_skinVariablesListener;

		std::vector<uint8_t> m_editorStateData;
	};
}
