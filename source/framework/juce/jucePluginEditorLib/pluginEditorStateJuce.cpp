#include "pluginEditorState.h"

#include "juceRmlUi/juceRmlComponent.h"
#include "juceUiLib/messageBoxJuce.h"

// The JUCE frontend's part of PluginEditorState: a message box parent is the skin's component

namespace jucePluginEditorLib
{
	genericUI::MessageBox::Parent PluginEditorState::getMessageBoxParent() const
	{
		return genericUI::toMessageBoxParent(getUiRoot());
	}
}
