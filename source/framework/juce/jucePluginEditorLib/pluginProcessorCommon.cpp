#include "pluginProcessor.h"

#include "pluginEditorState.h"

#include "patchmanager/patchmanager.h"

#include "baseLib/binarystream.h"

#include "juceUiLib/messageBox.h"

#include <cstring>
#include <map>

// The editor processor's members that only use the plug-in library and the Config, shared by every frontend.
// pluginProcessor.cpp has the JUCE ones: the settings file, the editor window and the MCP server

namespace jucePluginEditorLib
{
	namespace
	{
		constexpr const char* g_skinVariablePrefix = "skinvar_";
	}

	void Processor::initFromConfig()
	{
		loadGlobalSkinVariables();

		// The resampler mode a state carries wins, but until one is loaded the plugin uses whatever the
		// user picked last, and Mame HQ if they never picked anything. (BUG-10273, BUG-10277)
		const auto resamplerMode = getConfig().getIntValue("resamplerMode", static_cast<int>(synthLib::Resampler::Mode::MameHq));

		if (resamplerMode >= 0 && resamplerMode < static_cast<int>(synthLib::Resampler::Mode::Count))
			setResamplerMode(static_cast<synthLib::Resampler::Mode>(resamplerMode));
	}

	void Processor::finishConstruction()
	{
		getController();
		setLatencyBlocks(static_cast<uint32_t>(getConfig().getIntValue("latencyBlocks", static_cast<int>(getDefaultLatencyBlocks()))));

		// Last: a client calls tools on the server thread as soon as the discovery file lists this instance. Started
		// in the base constructor, a set_plugin_state ran while the product constructor still created the controller.
		// Not in the JUCE build helpers: they load the plugin only to read its properties, and two of them building in
		// parallel raced for port 13710, the loser crashed the build
		if (getConfig().getBoolValue("enableMcpServer", false) && !genericUI::MessageBox::isHeadlessHost())
			startMcpServer();
	}

	void Processor::loadGlobalSkinVariables()
	{
		// Globals are stored one config key per variable, prefixed so they cannot collide with the
		// plugin's own settings. Loading them does not report a change: nothing can be listening yet,
		// and a skin must not see its own stored value arrive as if the user had just edited it.
		std::map<std::string, pluginLib::SkinVariables::Value> values;

		auto& config = getConfig();

		for (const auto& key : config.getKeys())
		{
			if (key.rfind(g_skinVariablePrefix, 0) != 0)
				continue;

			const auto name = key.substr(std::strlen(g_skinVariablePrefix));

			if (name.empty())
				continue;

			values.insert_or_assign(name, pluginLib::SkinVariables::fromString(config.getValue(key)));
		}

		auto& vars = getSkinVariables();

		vars.setGlobalsFromStorage(std::move(values));

		m_skinVariablesListener.set(vars.evChanged, [this](const std::string& _name, const pluginLib::SkinVariables::Scope _scope)
		{
			if (_scope != pluginLib::SkinVariables::Scope::Global)
				return;

			const auto key = g_skinVariablePrefix + _name;

			if (const auto* v = getSkinVariables().get(_name, _scope))
				getConfig().setValue(key, pluginLib::SkinVariables::toString(*v));
			else
				getConfig().removeValue(key);

			getConfig().saveIfNeeded();
		});
	}

	bool Processor::setLatencyBlocks(const uint32_t _blocks)
	{
		if(!pluginLib::Processor::setLatencyBlocks(_blocks))
			return false;

		getConfig().setValue("latencyBlocks", static_cast<int>(_blocks));
		getConfig().saveIfNeeded();

		return true;
	}

	// FinalProcessor's destructor calls this first after the MCP server is off, so this is where teardown begins: the
	// MIDI inputs stop calling in before the editor, the patch manager, the controller and the device go away
	void Processor::destroyEditorState()
	{
		stopMcpServer();
		shutdown();
		m_editorState.reset();
	}

	void Processor::setPatchManager(patchManager::PatchManager* _patchManager)
	{
		m_patchManager.reset(_patchManager);
	}

	void Processor::destroyPatchManager()
	{
		// before the derived patch manager is destroyed: the host may delete the plugin on another thread than the
		// message thread, which may be in the middle of processPending()
		if(m_patchManager)
			m_patchManager->shutdown();
		m_patchManager.reset();
	}

	void Processor::saveChunkData(baseLib::BinaryStream& s)
	{
		pluginLib::Processor::saveChunkData(s);

		if(m_editorState)
		{
			m_editorStateData.clear();
			m_editorState->getPerInstanceConfig(m_editorStateData);
		}

		if(!m_editorStateData.empty())
		{
			baseLib::ChunkWriter cw(s, "EDST", 1);
			s.write(m_editorStateData);
		}

		if(m_patchManager)
		{
			std::vector<uint8_t> patchManagerData;
			m_patchManager->getPerInstanceConfig(patchManagerData);

			baseLib::ChunkWriter cw(s, "PMST", 1);
			s.write(patchManagerData);
		}

		getController().saveChunkData(s);
	}

	bool Processor::loadCustomData(const std::vector<uint8_t>& _sourceBuffer)
	{
		// if there is no chunk in the data, but the data is not empty, it's an old non-Vavra chunk that only carries the editor state
		if(!pluginLib::Processor::loadCustomData(_sourceBuffer))
		{
			m_editorStateData = _sourceBuffer;
			migratePatchManagerState(m_editorStateData);
		}

		if(m_editorState)
			m_editorState->setPerInstanceConfig(m_editorStateData);

		return true;
	}

	void Processor::loadChunkData(baseLib::ChunkReader& _cr)
	{
		pluginLib::Processor::loadChunkData(_cr);

		_cr.add("EDST", 1, [this](baseLib::BinaryStream& _binaryStream, unsigned _version)
		{
			_binaryStream.read(m_editorStateData);
			migratePatchManagerState(m_editorStateData);
		});

		// saved after EDST, so it wins over a patch manager state migrated from there
		_cr.add("PMST", 1, [this](baseLib::BinaryStream& _binaryStream, unsigned _version)
		{
			std::vector<uint8_t> patchManagerData;
			_binaryStream.read(patchManagerData);
			if(m_patchManager)
				m_patchManager->setPerInstanceConfig(patchManagerData);
		});

		getController().loadChunkData(_cr);
	}

	void Processor::migratePatchManagerState(const std::vector<uint8_t>& _editorStateData) const
	{
		// the editor state carried the patch manager state before the processor owned the patch manager
		if(!m_patchManager || _editorStateData.size() < sizeof(uint32_t))
			return;

		// an old version that didn't use chunks yet
		baseLib::BinaryStream oldStream(_editorStateData);
		if(oldStream.read<uint32_t>() == 1)
		{
			m_patchManager->setPerInstanceConfig(_editorStateData);
			return;
		}

		baseLib::BinaryStream s(_editorStateData);
		baseLib::ChunkReader cr(s);
		cr.add("pmDt", 2, [this](baseLib::BinaryStream& _s, uint32_t/* _version*/)
		{
			std::vector<uint8_t> data;
			_s.read(data);
			m_patchManager->setPerInstanceConfig(data);
		});
		cr.read();
	}
}
