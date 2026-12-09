#include "part_button.h"

#include <RmlUi/Core/Element.h>

#include "jucePluginLib/filetype.h"
#include "jucePluginLib/patchmanager/patchmanager.h"

#include "clipboard_patches.h"
#include "list_model.h"
#include "patch_drag.h"
#include "patchmanager_ui_rml.h"
#include "rml_elem_tree.h"	// helper

namespace pulpPatchManagerUi
{
	namespace
	{
		// the one patch a drag from the list carries, else null
		pluginLib::patchDB::PatchPtr patchFromList(const rml::DragSource* _source)
		{
			if (!dynamic_cast<const rml::ElemListEntry*>(_source))
				return {};
			const auto patches = PatchDragData::patchesOf(_source);
			return patches.size() == 1 ? patches.front() : nullptr;
		}
	}

	PartButton::PartButton(Rml::Element* _button, PatchManagerUiRml& _pm, const uint8_t _part) : m_button(_button), m_pm(_pm), m_part(_part)
	{
		DragSource::init(_button);
		DragTarget::init(_button);
		setAllowLocations(false, false);
		_button->SetProperty(Rml::PropertyId::Drag, Rml::Property(Rml::Style::Drag::Clone));
		_button->AddEventListener(Rml::EventId::Mousedown, &m_menuListener);
	}

	void PartButton::MenuListener::ProcessEvent(Rml::Event& _event)
	{
		// a right-click (the host's context press arrives as the right button)
		if (!rml::helper::isContextMenu(_event))
			return;
		_event.StopPropagation();
		m_owner.openContextMenu(_event);
	}

	PartButton::~PartButton()
	{
		m_button->RemoveEventListener(Rml::EventId::Mousedown, &m_menuListener);
		DragSource::release();
		DragTarget::release();
	}

	std::unique_ptr<rml::DragData> PartButton::createDragData()
	{
		return std::make_unique<PatchDragData>(m_pm, m_part);
	}

	bool PartButton::canDrop(const Rml::Event& _event, const rml::DragSource* _source)
	{
		if (const auto* data = PatchDragData::fromSource(_source))
			return !data->isPartValid() || data->getPart() != m_part;
		return DragTarget::canDrop(_event, _source);
	}

	bool PartButton::canDropFiles(const Rml::Event&, const std::vector<std::string>& _files)
	{
		return _files.size() == 1;
	}

	void PartButton::drop(const Rml::Event&, const rml::DragSource* _source, const rml::DragData* _data)
	{
		auto& db = m_pm.getDB();

		// another part: its patch onto this one
		if (const auto* data = PatchDragData::fromData(_data); data && data->isPartValid())
		{
			if (data->getPart() == m_part)
				return;
			db.copyPart(m_part, static_cast<uint8_t>(data->getPart()));
		}

		const auto patch = patchFromList(_source);
		if (!patch)
			return;

		auto& list = m_pm.getListModel();
		if (db.getCurrentPart() == m_part)
		{
			// as a click on the row would: selected in the list and activated
			list.setSelectedPatches(std::set<pluginLib::patchDB::PatchPtr>{patch});
			list.activateSelectedPatch();
		}
		else
		{
			db.setSelectedPatch(m_part, patch, list.getSearchHandle());
		}
	}

	void PartButton::dropFiles(const Rml::Event&, const rml::FileDragData*, const std::vector<std::string>& _files)
	{
		if (_files.empty())
			return;
		if (!m_pm.getDB().activatePatch(_files.front(), m_part))
		{
			m_pm.showMessage(m_pm.getProductName(),
				"Failed to load patch. Make sure that the format is supported and that the file only contains one patch.\n"
				"\n"
				"Drag files with multiple patches onto the Patch Manager instead to import them");
		}
	}

	void PartButton::openContextMenu(const Rml::Event& _event)
	{
		PatchManagerUiRml::Menu menu;
		menu.push_back({"Copy Patch to Clipboard", [this] { copyPatchToClipboard(); }});
		const auto clipboard = m_pm.getClipboardPatches();
		PatchManagerUiRml::MenuEntry paste{"Paste Patch from Clipboard", [this] { pastePatchFromClipboard(); }};
		paste.enabled = clipboard.size() == 1;
		menu.push_back(std::move(paste));
		m_pm.showMenu(std::move(menu), _event);
	}

	void PartButton::copyPatchToClipboard()
	{
		auto& db = m_pm.getDB();
		const auto patch = db.requestPatchForPart(m_part);
		if (!patch)
			return;
		const auto sysex = db.applyModifications(patch, pluginLib::FileType::Empty, pluginLib::ExportType::Clipboard);
		const auto text = clipboardTextForSysex(m_pm.getProductName(), m_pm.getProductVersion(), m_pm.getProductVersionNumber(),
			std::vector<uint8_t>(sysex.begin(), sysex.end()));
		if (!text.empty())
			m_pm.setClipboardText(text);
	}

	bool PartButton::pastePatchFromClipboard()
	{
		const auto patches = m_pm.getClipboardPatches();
		return patches.size() == 1 && m_pm.getDB().activatePatch(patches.front(), m_part);
	}
}
