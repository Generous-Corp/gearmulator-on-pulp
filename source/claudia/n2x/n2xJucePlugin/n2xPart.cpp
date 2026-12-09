#include "n2xPart.h"

#include "n2xController.h"
#include "n2xEditor.h"

#include "jucePluginEditorLib/pluginProcessor.h"

namespace n2xJucePlugin
{
	Part::Part(Rml::Element* _button, Editor& _editor) : PartButton(_button, _editor), m_editor(_editor)
	{
	}

	void Part::onClick(Rml::Event& e)
	{
		if(!m_editor.getN2xController().setCurrentPart(getPart()))
		{
			m_editor.getProcessor().getMainThreadQueue().post([this, alive = m_editor.getLifetimeToken()]
			{
				if (alive.expired())
					return;
				// FIXME: why?
				setChecked(true);
			});
		}
	}
}
