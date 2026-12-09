#pragma once

#include "jucePluginLib/parameterlistener.h"
#include "juceRmlUi/rmlCanvasGraphics.h"

#include "juceRmlUi/rmlElemCanvas.h"

#include <cstdint>

namespace pluginLib
{
	class Parameter;
	class Controller;
}

namespace genericVirusUI
{
	class VirusEditor;

	class ArpUserPattern
	{
	public:
		using BoundParam = std::pair<pluginLib::Parameter*, pluginLib::ParameterListener>;

		ArpUserPattern(const VirusEditor& _editor, Rml::Element* _parent);
		~ArpUserPattern();

		void paint(juceRmlUi::CanvasGraphics& g) const;

		void onCurrentPartChanged();
	private:
		void unbindParameters();
		void bindParameters();
		static void unbindParameter(BoundParam& _parameter);

		BoundParam bindParameter(const std::string& _name) const;

		void onParameterChanged() const;

		struct Step
		{
			BoundParam length;
			BoundParam velocity;
			BoundParam bitfield;
		};

		pluginLib::Controller& m_controller;
		std::array<Step, 32> m_steps;
		BoundParam m_patternLength;

		uint32_t m_colRectFillActive = 0xddffffff;	// 0xAARRGGBB
		uint32_t m_colRectFillInactive = 0x77aaaaaa;
		float m_gradientStrength = 0.0f;
		juceRmlUi::ElemCanvas* m_canvas;
	};
}
