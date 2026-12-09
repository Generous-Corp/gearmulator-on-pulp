#pragma once

#include <functional>
#include <string>
#include <vector>

#include "baseLib/event.h"

#include "virusLib/frontpanelState.h"

#include "jucePluginLib/mainThread.h"

namespace juceRmlUi
{
	class ElemButton;
}

namespace juceRmlUi
{
	class ElemKnob;
}

namespace Rml
{
	class Element;
	class Event;
}

namespace genericVirusUI
{
	class PartButton;
	class VirusEditor;

	class Parts : pluginLib::MainThreadTimer
	{
	public:
		explicit Parts(VirusEditor& _editor);
		~Parts() override;

		void onProgramChange() const;
		void onPlayModeChanged() const;
		void onCurrentPartChanged() const;

		// an entry of the part MIDI channel menu
		struct MenuItem
		{
			std::string name;
			bool checked = false;
			std::function<void()> action;
		};

		// shows the part MIDI channel menu at the mouse, the way the build shows menus: a juce::PopupMenu in the JUCE
		// build (PartsJuce.cpp), a juceRmlUi::Menu where JUCE is not available
		static void showMenu(const std::vector<MenuItem>& _items, const Rml::Event& _mouseEvent);

	private:
		void selectPart(size_t _part) const;
		void selectPartMidiChannel(size_t _part, const Rml::Event& _mouseEvent) const;
		void selectPrevPreset(size_t _part) const;
		void selectNextPreset(size_t _part) const;

		void updatePresetNames() const;
		void updateSelectedPart() const;
		void updateAll() const;
		void updateSingleOrMultiMode() const;

		void timerCallback() override;

		void setEnabled(Rml::Element* _element, bool _enabled);

		VirusEditor& m_editor;

		std::vector<juceRmlUi::ElemButton*> m_partSelect;
		std::vector<Rml::Element*> m_presetPrev;
		std::vector<Rml::Element*> m_presetNext;

		std::vector<juceRmlUi::ElemKnob*> m_partVolume;
		std::vector<juceRmlUi::ElemKnob*> m_partPan;
		std::vector<Rml::Element*> m_partActive;

		std::vector<std::unique_ptr<PartButton>> m_presetName;

		virusLib::FrontpanelState m_frontpanelState;
		baseLib::EventListener<virusLib::FrontpanelState> m_onFrontpanelStateChanged;
	};
}
