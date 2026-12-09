#pragma once

// Geometry for the Pulp build's CanvasGraphics: how a CanvasPath becomes points, its
// bounds, a stroke's outline, and a gradient's lookup table. No drawing here; see
// pulpCanvasGraphics.cpp for the rasteriser.
//
// The path model is the one the original build's paths use, so a client draws the same
// shapes in both builds: an arc is a polyline in 0.05 rad steps, a rectangle a closed
// sub-path starting at its bottom-left corner, and a line, quadratic or cubic with no
// current point starts a sub-path at the origin.

#include "juceRmlUi/rmlCanvasGraphics.h"

#include <cstdint>
#include <utility>
#include <vector>

struct plutovg_path;

namespace juceRmlUi::canvasImpl
{
	struct Point
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	// One drawing step after rectangles and arcs are expanded.
	struct Element
	{
		enum class Op : uint8_t { Move, Line, Quad, Cubic, Close };

		Op op = Op::Close;
		Point p[3];		// Quad: control, end; Cubic: two controls, end; Move/Line: p[0]
	};

	std::vector<Element> expand(const CanvasPath& _path);

	// Adds the path, moved by (_dx, _dy), to a plutovg path.
	void toPlutovg(const CanvasPath& _path, plutovg_path* _out, float _dx = 0.0f, float _dy = 0.0f);

	struct Polyline
	{
		std::vector<Point> points;
		bool closed = false;
	};

	// Sub-paths as straight lines, curves flattened.
	std::vector<Polyline> flatten(const CanvasPath& _path);

	// The smallest integer rectangle that contains every point of the path, control
	// points included. An empty path gives an empty rectangle at the origin.
	CanvasRectI pathBounds(const CanvasPath& _path);

	// The outline of the stroked path, as closed sub-paths that cover the stroke when
	// filled with the non-zero winding rule: one quadrilateral per segment, plus joins
	// and caps. All pieces wind the same way, so overlaps do not cancel.
	CanvasPath strokeOutline(const CanvasPath& _path, const CanvasStroke& _stroke);

	// A miter is cut to a bevel when its length exceeds this many line widths
	// (SVG's stroke-miterlimit), matching the original build's strokes.
	float miterLimit();

	// The gradient's stops in the order the original build's gradients keep them: a stop at
	// or below offset 0 replaces the first one, any other goes after the stops with the
	// same offset.
	std::vector<std::pair<float, uint32_t>> orderedStops(const CanvasLinearGradient& _gradient);

	// _count premultiplied 0xAARRGGBB colours across the stops.
	std::vector<uint32_t> lookupTable(const CanvasLinearGradient& _gradient, int _count);

	// Non-premultiplied 0xAARRGGBB to premultiplied.
	uint32_t premultiply(uint32_t _argb);
}
