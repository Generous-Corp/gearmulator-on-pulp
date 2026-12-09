#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "rmlCanvasGraphics.h"

struct lua_State;

namespace juceRmlUi
{
	class ElemCanvas;

	// HTML5 CanvasGradient. Lua owns this object, while a fill or stroke style shares its data, so colour
	// stops added after the gradient was assigned still apply, as they do in HTML5.
	struct CanvasPoint
	{
		float x = 0.0f;
		float y = 0.0f;

		bool operator==(const CanvasPoint& _other) const { return x == _other.x && y == _other.y; }
	};

	struct CanvasGradient
	{
		struct Data
		{
			bool radial = false;
			CanvasPoint start, end;	// linear: the gradient line, radial: the centres of the two circles
			float startRadius = 0.0f;
			float endRadius = 0.0f;
			std::vector<std::pair<float, uint32_t>> stops;	// ARGB by offset, equal offsets in the order they were added
		};

		std::shared_ptr<Data> data;
	};

	// HTML5 fillStyle / strokeStyle: a colour, or a gradient if one is set
	struct CanvasStyle
	{
		uint32_t colour = 0xff000000;	// ARGB, opaque black
		std::shared_ptr<CanvasGradient::Data> gradient;
	};

	// Minimal HTML5-canvas-style 2D drawing context. It wraps a CanvasGraphics
	// that is only valid while a canvas paint callback is running; outside of
	// that window graphics() is null and drawing methods are no-ops.
	class Context2D
	{
	public:
		explicit Context2D(ElemCanvas* _canvas) : m_canvas(_canvas) {}

		void begin(CanvasGraphics& _g)
		{
			m_graphics = &_g;
			// the graphics outlives the paint, a clip() must not
			_g.saveState();
		}
		void end()
		{
			m_graphics->restoreState();
			m_graphics = nullptr;
			m_path.clear();
			m_pathStarted = false;
		}

		CanvasGraphics* graphics() const { return m_graphics; }
		ElemCanvas* canvas() const { return m_canvas; }

		CanvasPath& path() { return m_path; }
		bool& pathStarted() { return m_pathStarted; }

		// HTML5 context state
		CanvasStyle fillStyle;
		CanvasStyle strokeStyle;
		float lineWidth = 1.0f;
		CanvasJoin lineJoin = CanvasJoin::Mitered;
		CanvasCap lineCap = CanvasCap::Butt;

	private:
		ElemCanvas* m_canvas;
		CanvasGraphics* m_graphics = nullptr;
		CanvasPath m_path;
		bool m_pathStarted = false;
	};

	// Registers the "Canvas" (canvas element), "CanvasContext" and "CanvasGradient"
	// Lua types. Call once, after Rml::Lua::Initialise.
	void registerCanvasLua(lua_State* _L);
}
