#include "n2xPatchManager.h"

#include "n2xController.h"
#include "n2xEditor.h"
#include "n2xFileType.h"
#include "n2xPatchDbLogic.h"

#include "jucePluginEditorLib/pluginProcessor.h"

#include "n2xLib/n2xmiditypes.h"

namespace n2xJucePlugin
{
	static constexpr std::initializer_list<jucePluginEditorLib::patchManager::GroupType> g_groupTypes =
	{
		jucePluginEditorLib::patchManager::GroupType::Favourites,
		jucePluginEditorLib::patchManager::GroupType::MidiBanks,
		jucePluginEditorLib::patchManager::GroupType::LocalStorage,
		jucePluginEditorLib::patchManager::GroupType::DataSources,
	};

	PatchManager::PatchManager(jucePluginEditorLib::Processor& _processor)
	: jucePluginEditorLib::patchManager::PatchManager(_processor, g_groupTypes)
	, m_controller(static_cast<Controller&>(_processor.getController()))
	{
		setTagTypeName(pluginLib::patchDB::TagType::CustomA, "Patch Type");
		startLoaderThread();
		addGroupTreeItemForTag(pluginLib::patchDB::TagType::CustomA);
	}

	bool PatchManager::requestPatchForPart(pluginLib::patchDB::Data& _data, const uint32_t _part, const uint64_t _userData)
	{
		if(_userData)
			_data = m_controller.createMultiDump(n2x::SysexByte::MultiDumpBankA, 0);
		else
			_data = m_controller.createSingleDump(n2x::SysexByte::SingleDumpBankA, 0, static_cast<uint8_t>(_part));
		return !_data.empty();
	}

	pluginLib::patchDB::PatchPtr PatchManager::initializePatch(pluginLib::patchDB::Data&& _sysex, const std::string& _defaultPatchName)
	{
		return patchDbLogic::initializePatch(std::move(_sysex), _defaultPatchName);
	}

	pluginLib::patchDB::Data PatchManager::applyModifications(const pluginLib::patchDB::PatchPtr& _patch, const pluginLib::FileType& _fileType, pluginLib::ExportType _exportType) const
	{
		return patchDbLogic::applyModifications(_patch, _fileType, _exportType);
	}

	bool PatchManager::activatePatch(const pluginLib::patchDB::PatchPtr& _patch, const uint32_t _part)
	{
		if(!m_controller.activatePatch(_patch->sysex, _part))
			return false;

		onPatchActivated(_patch, _part);
		return true;
	}

	void PatchManager::onPatchActivated(const pluginLib::patchDB::PatchPtr& _patch, const uint32_t _part) const
	{
		// what the editor shows for the patch, and what it does in its program mode
		if(auto* editor = dynamic_cast<Editor*>(getEditor()))
			editor->onPatchActivated(_patch, _part);
	}

	pluginLib::patchDB::Data PatchManager::prepareProgramChangeData(const pluginLib::patchDB::PatchPtr& _patch) const
	{
		// activatePatch() sends a patch as it is
		return _patch->sysex;
	}

	bool PatchManager::createProgramChangeEvents(std::vector<synthLib::SMidiEvent>& _events, const pluginLib::patchDB::PatchPtr&, const pluginLib::patchDB::Data& _data, const uint32_t _part) const
	{
		// a performance loads on the message thread
		if(_part >= m_controller.getPartCount())
			return false;

		synthLib::SMidiEvent ev(synthLib::MidiEventSource::Editor);

		if(!Controller::createSingleEditBufferDump(ev.sysex, _data, static_cast<uint8_t>(_part)))
			return false;

		_events.push_back(std::move(ev));
		return true;
	}

	void PatchManager::onProgramChangeLoaded(const pluginLib::patchDB::PatchPtr& _patch, const uint32_t _part)
	{
		m_controller.onSingleSent(static_cast<uint8_t>(_part));
		onPatchActivated(_patch, _part);
	}

	bool PatchManager::parseFileData(pluginLib::patchDB::DataList& _results, const pluginLib::patchDB::Data& _data, const std::string& _filename)
	{
		return jucePluginEditorLib::patchManager::PatchManager::parseFileData(_results, _data, _filename);
	}

	std::string PatchManager::getPatchName(const pluginLib::patchDB::Data& _sysex, const std::string& _defaultPatchName/* = {}*/)
	{
		return patchDbLogic::getPatchName(_sysex, _defaultPatchName);
	}

	bool PatchManager::isValidPatchDump(const pluginLib::patchDB::Data& _sysex)
	{
		return patchDbLogic::isValidPatchDump(_sysex);
	}
}
