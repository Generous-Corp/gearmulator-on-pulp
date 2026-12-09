// genericUI::Editor's JSON-skin half in the Pulp build. Legacy JSON skins are converted to
// RML by the original (its first load writes the .rml next to the .json); the Pulp build has
// no converter, so loading one fails here and the editor shows the "open it once in the
// original" alert (P3 interim exception). A converted skin loads as an ordinary RML skin.

#include "juceUiLib/editor.h"

#include <stdexcept>

namespace genericUI
{
	void Editor::create(const std::string& _jsonFilename)
	{
		throw std::runtime_error("legacy JSON skin " + _jsonFilename + " is not supported by this build; open it once in the original, which converts it to RML");
	}

	const UiObject& Editor::getRootObject() const
	{
		throw std::logic_error("no JSON skin object tree in this build");
	}
}
