#pragma once

// A part button of the editor as the patch manager sees it: a drag source carrying the part (its patch is
// requested when needed), and a drop target that takes another part (copied onto this one), a single
// patch dragged from the list (loaded onto this part), or one file (loaded onto this part). Its context
// menu copies the part's patch to the clipboard in the product's copy format or pastes one from it.
// Mirrors jucePluginEditorLib::PartButton; selecting the part on a click stays with the product.

#include <cstdint>

#include <RmlUi/Core/EventListener.h>

#include "rml_drag.h"

namespace Rml
{
	class Element;
	class Event;
}

namespace pulpPatchManagerUi
{
	class PatchManagerUiRml;

	class PartButton final : public rml::DragSource, public rml::DragTarget
	{
	public:
		PartButton(Rml::Element* _button, PatchManagerUiRml& _pm, uint8_t _part);
		~PartButton() override;

		uint8_t getPart() const { return m_part; }
		Rml::Element* getButton() const { return m_button; }

		std::unique_ptr<rml::DragData> createDragData() override;
		bool canDrop(const Rml::Event& _event, const rml::DragSource* _source) override;
		bool canDropFiles(const Rml::Event& _event, const std::vector<std::string>& _files) override;
		void drop(const Rml::Event& _event, const rml::DragSource* _source, const rml::DragData* _data) override;
		void dropFiles(const Rml::Event& _event, const rml::FileDragData* _data, const std::vector<std::string>& _files) override;

		// "Copy Patch to Clipboard", "Paste Patch from Clipboard" (with exactly one patch on the clipboard)
		void openContextMenu(const Rml::Event& _event);
		void copyPatchToClipboard();
		bool pastePatchFromClipboard();

	private:
		class MenuListener final : public Rml::EventListener
		{
		public:
			explicit MenuListener(PartButton& _owner) : m_owner(_owner) {}
			void ProcessEvent(Rml::Event& _event) override;
		private:
			PartButton& m_owner;
		};

		Rml::Element* m_button;
		MenuListener m_menuListener{*this};
		PatchManagerUiRml& m_pm;
		uint8_t m_part;
	};
}
