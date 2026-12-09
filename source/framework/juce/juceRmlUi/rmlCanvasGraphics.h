#pragma once

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace juceRmlUi
{
	// A 2D drawing surface for canvas elements, without any UI framework's types.
	//
	// Canvas clients (the LCD, the colour picker, the Lua canvas and the product
	// editors' graphs) draw through this interface. rmlCanvasGraphicsJuce.cpp
	// implements it on a JUCE Graphics context drawing into a JUCE Image, which is what the
	// canvas element used directly before; another frontend provides its own.
	//
	// Conventions every implementation keeps:
	// - Coordinates are in pixels of the canvas texture, origin top-left, y down; integer
	//   coordinates are pixel edges, pixel centres are at +0.5.
	// - Paths fill with the non-zero winding rule.
	// - setColour and gradient stops are 0xAARRGGBB, not premultiplied (JUCE's
	//   Colour::getARGB() layout); only CanvasImage pixels are premultiplied.
	// - saveState/restoreState save and restore the clip, the fill source and the
	//   translation. Stroke settings are passed per call and are not state.
	// - Where the drawing is not exact geometry (anti-aliasing coverage, arc and curve
	//   flattening, gradient interpolation, stroke joins and caps), an implementation
	//   matches the JUCE implementation by measurement; geometric exactness alone is
	//   not the target.
	// There is no text API: no canvas client draws text.

	struct CanvasRect
	{
		float x = 0, y = 0, width = 0, height = 0;
	};

	struct CanvasRectI
	{
		int x = 0, y = 0, width = 0, height = 0;

		bool isEmpty() const { return width <= 0 || height <= 0; }
	};

	// A path as a list of drawing commands, built with JUCE Path's vocabulary. Rectangles
	// and arcs stay commands of their own, so that each implementation adds them the way
	// its own path type does.
	class CanvasPath
	{
	public:
		enum class Op : uint8_t
		{
			MoveTo,		// v0, v1
			LineTo,		// v0, v1
			QuadTo,		// v0, v1 control; v2, v3 end
			CubicTo,	// v0, v1 and v2, v3 controls; v4, v5 end
			Close,
			Rect,		// v0, v1, v2, v3: x, y, width, height; a closed sub-path of its own
			Arc,		// v0..v6: centre x, y, radius x, y, rotation, from, to (radians clockwise
						// from 12 o'clock); newSubPath: start a new sub-path instead of continuing
		};

		struct Command
		{
			Op op = Op::Close;
			float v[7] = {};
			bool newSubPath = false;
		};

		void startNewSubPath(float _x, float _y) { add(Op::MoveTo, {_x, _y}); }
		void lineTo(float _x, float _y) { add(Op::LineTo, {_x, _y}); }
		void quadraticTo(float _cx, float _cy, float _x, float _y) { add(Op::QuadTo, {_cx, _cy, _x, _y}); }
		void cubicTo(float _c1x, float _c1y, float _c2x, float _c2y, float _x, float _y) { add(Op::CubicTo, {_c1x, _c1y, _c2x, _c2y, _x, _y}); }
		void closeSubPath() { add(Op::Close, {}); }
		void addRectangle(float _x, float _y, float _w, float _h) { add(Op::Rect, {_x, _y, _w, _h}); }
		void addCentredArc(float _cx, float _cy, float _rx, float _ry, float _rotation, float _from, float _to, bool _startAsNewSubPath)
		{
			add(Op::Arc, {_cx, _cy, _rx, _ry, _rotation, _from, _to});
			m_commands.back().newSubPath = _startAsNewSubPath;
		}

		void clear() { m_commands.clear(); }
		bool isEmpty() const { return m_commands.empty(); }

		const std::vector<Command>& getCommands() const { return m_commands; }

	private:
		void add(const Op _op, const std::initializer_list<float> _v)
		{
			Command c;
			c.op = _op;
			size_t i = 0;
			for (const float f : _v)
				c.v[i++] = f;
			m_commands.push_back(c);
		}

		std::vector<Command> m_commands;
	};

	enum class CanvasJoin : uint8_t { Mitered, Curved, Beveled };
	enum class CanvasCap : uint8_t { Butt, Square, Rounded };

	struct CanvasStroke
	{
		float width = 1.0f;
		CanvasJoin join = CanvasJoin::Mitered;
		CanvasCap cap = CanvasCap::Butt;
	};

	// A linear gradient between two points, with colour stops by offset 0..1. Equal offsets
	// keep the order they were added in.
	struct CanvasLinearGradient
	{
		float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
		std::vector<std::pair<float, uint32_t>> stops;
	};

	// Premultiplied ARGB pixels, top-left origin, rows of width pixels.
	struct CanvasImage
	{
		int width = 0;
		int height = 0;
		std::vector<uint32_t> pixels;
	};

	// Colour conversions the canvas clients use, with the same arithmetic as the drawing
	// implementation's colour type. Hue, saturation, brightness and alpha are 0..1.
	namespace canvasColour
	{
		uint32_t fromHSV(float _hue, float _saturation, float _brightness, float _alpha);
		void getHSB(uint32_t _argb, float& _hue, float& _saturation, float& _brightness);
		// the colour with its hue replaced, saturation, brightness and alpha kept
		uint32_t withHue(uint32_t _argb, float _hue);
		// the colour darkened by _amount (0: unchanged), alpha kept
		uint32_t darker(uint32_t _argb, float _amount);
		// "RRGGBB", or "AARRGGBB" with _includeAlpha, upper case hex digits
		std::string toDisplayString(uint32_t _argb, bool _includeAlpha);
	}

	// Number and text conversions the canvas clients use, with the drawing implementation's
	// own rounding and parsing, so that a client behaves the same on every implementation.
	namespace canvasMath
	{
		// the nearest integer
		int roundToInt(double _value);
	}

	namespace canvasText
	{
		// the hex digits in _text as a number, other characters skipped
		uint64_t hexValue(const std::string& _text);
		// the integer at the start of _text, after leading white space; 0 if there is none
		int intValue(const std::string& _text);
		// the number at the start of _text, after leading white space; 0 if there is none
		float floatValue(const std::string& _text);
	}

	class CanvasGraphics
	{
	public:
		virtual ~CanvasGraphics() = default;

		virtual int getWidth() const = 0;
		virtual int getHeight() const = 0;

		// fill sources: a solid colour, a linear gradient, or an image placed at an offset
		virtual void setColour(uint32_t _argb) = 0;
		virtual void setLinearGradient(const CanvasLinearGradient& _gradient) = 0;
		// The image is copied. Outside it the fill paints nothing (transparent); the offset is
		// applied as given, the caller passes whole pixels.
		virtual void setImageFill(const CanvasImage& _image, float _offsetX, float _offsetY) = 0;

		virtual void fillAll() = 0;
		virtual void fillAll(uint32_t _argb) = 0;
		virtual void fillRect(const CanvasRect& _rect) = 0;
		virtual void fillRect(const CanvasRectI& _rect) = 0;
		virtual void fillEllipse(const CanvasRect& _bounds) = 0;
		// a one-pixel line, and a line of a given thickness: two calls, as each implementation
		// may draw them differently
		virtual void drawLine(float _x1, float _y1, float _x2, float _y2) = 0;
		virtual void drawLine(float _x1, float _y1, float _x2, float _y2, float _thickness) = 0;
		virtual void fillPath(const CanvasPath& _path) = 0;
		// The path moved by (_dx, _dy) as part of the fill, not through the surface's own
		// translation (the LCD draws every cell from one glyph path this way).
		virtual void fillPath(const CanvasPath& _path, float _dx, float _dy) = 0;
		virtual void strokePath(const CanvasPath& _path, const CanvasStroke& _stroke) = 0;

		// Replaces the pixels from the top-left corner with _image's, unblended and unclipped.
		virtual void writePixels(const CanvasImage& _image) = 0;

		// Sets the pixels of _rect to transparent, replacing them instead of blending (HTML5
		// clearRect). It is limited to the current clip, with the clip's own edge coverage.
		virtual void clearRect(const CanvasRectI& _rect) = 0;
		// Every pixel transparent, regardless of the clip.
		virtual void clear() = 0;

		virtual void saveState() = 0;
		virtual void restoreState() = 0;
		virtual void reduceClipRegion(const CanvasPath& _path) = 0;
		virtual void reduceClipRegion(const CanvasRectI& _rect) = 0;
		virtual CanvasRectI getClipBounds() const = 0;
		virtual void addTranslation(float _x, float _y) = 0;

		// The outline of _path stroked with _stroke, as a path to fill.
		virtual CanvasPath createStrokedPath(const CanvasPath& _path, const CanvasStroke& _stroke) const = 0;

		// The integer rectangle that contains the path's bounds.
		virtual CanvasRectI getPathBounds(const CanvasPath& _path) const = 0;

		// _count colours interpolated across the gradient's stops, the way this surface
		// interpolates a gradient fill. Premultiplied ARGB.
		virtual std::vector<uint32_t> createGradientLookupTable(const CanvasLinearGradient& _gradient, int _count) const = 0;
	};
}
