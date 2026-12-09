// The Pulp build's part of PluginEditorState (the original build's is pluginEditorStateJuce.cpp)

#include "jucePluginEditorLib/pluginEditorState.h"

namespace jucePluginEditorLib
{
	// No parent: Pulp's message box then uses the open editor's view (pulpUiLib's DefaultParent, which the
	// editor window registers), which is the skin's view
	genericUI::MessageBox::Parent PluginEditorState::getMessageBoxParent() const
	{
		return nullptr;
	}
}
