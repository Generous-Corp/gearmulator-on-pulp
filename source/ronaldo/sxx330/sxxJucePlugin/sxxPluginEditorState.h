#pragma once

#include "jucePluginEditorLib/pluginEditorState.h"

namespace sxxJucePlugin
{
	class Processor;

	class PluginEditorState : public jucePluginEditorLib::PluginEditorState
	{
	public:
		PluginEditorState(Processor& _processor, const std::vector<jucePluginEditorLib::Skin>& _includedSkins);
		void initContextMenu(juceRmlUi::Menu& _menu) override;

		jucePluginEditorLib::Editor* createEditor(const jucePluginEditorLib::Skin& _skin) override;
	};
}
