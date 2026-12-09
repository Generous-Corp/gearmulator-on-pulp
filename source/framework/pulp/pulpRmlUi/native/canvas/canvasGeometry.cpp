#include "canvasGeometry.h"

#include <algorithm>
#include <cmath>

#include "plutovg.h"

namespace juceRmlUi::canvasImpl
{
	namespace
	{
		// the step, in radians, between the points of an arc
		constexpr float g_arcStep = 0.05f;

		Point arcPoint(const float _cx, const float _cy, const float _rx, const float _ry, const float _cosR, const float _sinR, const float _angle)
		{
			// clockwise from 12 o'clock, then rotated clockwise around the centre
			const float px = _rx * std::sin(_angle);
			const float py = -_ry * std::cos(_angle);
			return { _cx + _cosR * px - _sinR * py, _cy + _sinR * px + _cosR * py };
		}

		class Builder
		{
		public:
			void move(const Point& _p)
			{
				m_out.push_back({ Element::Op::Move, { _p } });
			}

			void line(const Point& _p)
			{
				startIfEmpty();
				m_out.push_back({ Element::Op::Line, { _p } });
			}

			void quad(const Point& _c, const Point& _p)
			{
				startIfEmpty();
				m_out.push_back({ Element::Op::Quad, { _c, _p } });
			}

			void cubic(const Point& _c1, const Point& _c2, const Point& _p)
			{
				startIfEmpty();
				m_out.push_back({ Element::Op::Cubic, { _c1, _c2, _p } });
			}

			void close()
			{
				if (!m_out.empty() && m_out.back().op != Element::Op::Close)
					m_out.push_back({ Element::Op::Close, {} });
			}

			void rect(float _x, float _y, float _w, float _h)
			{
				auto x1 = _x, y1 = _y, x2 = _x + _w, y2 = _y + _h;
				if (_w < 0)
					std::swap(x1, x2);
				if (_h < 0)
					std::swap(y1, y2);
				move({ x1, y2 });
				line({ x1, y1 });
				line({ x2, y1 });
				line({ x2, y2 });
				close();
			}

			void arc(const float* _v, const bool _newSubPath)
			{
				const float cx = _v[0], cy = _v[1], rx = _v[2], ry = _v[3];
				const float from = _v[5], to = _v[6];
				if (!(rx > 0.0f && ry > 0.0f))
					return;

				const float cosR = std::cos(_v[4]);
				const float sinR = std::sin(_v[4]);
				auto angle = from;

				if (_newSubPath)
					move(arcPoint(cx, cy, rx, ry, cosR, sinR, angle));

				if (from < to)
				{
					if (_newSubPath)
						angle += g_arcStep;
					while (angle < to)
					{
						line(arcPoint(cx, cy, rx, ry, cosR, sinR, angle));
						angle += g_arcStep;
					}
				}
				else
				{
					if (_newSubPath)
						angle -= g_arcStep;
					while (angle > to)
					{
						line(arcPoint(cx, cy, rx, ry, cosR, sinR, angle));
						angle -= g_arcStep;
					}
				}

				line(arcPoint(cx, cy, rx, ry, cosR, sinR, to));
			}

			std::vector<Element> take() { return std::move(m_out); }

		private:
			void startIfEmpty()
			{
				if (m_out.empty())
					move({ 0.0f, 0.0f });
			}

			std::vector<Element> m_out;
		};

		float cross(const Point& _a, const Point& _b) { return _a.x * _b.y - _a.y * _b.x; }
		Point sub(const Point& _a, const Point& _b) { return { _a.x - _b.x, _a.y - _b.y }; }
		Point add(const Point& _a, const Point& _b) { return { _a.x + _b.x, _a.y + _b.y }; }
		Point mul(const Point& _a, const float _s) { return { _a.x * _s, _a.y * _s }; }
		float length(const Point& _a) { return std::sqrt(_a.x * _a.x + _a.y * _a.y); }

		// Points of a quadratic or cubic, enough that the chords stay within a
		// quarter pixel of the curve.
		int curveSteps(const float _controlLength)
		{
			return std::clamp(static_cast<int>(std::ceil(std::sqrt(_controlLength * 2.0f))), 2, 256);
		}

		// Appends a closed polygon to the outline, wound so that its signed area
		// (y down) is positive.
		void addPolygon(CanvasPath& _out, std::vector<Point> _points)
		{
			if (_points.size() < 3)
				return;

			float area = 0.0f;
			for (size_t i = 0; i < _points.size(); ++i)
				area += cross(_points[i], _points[(i + 1) % _points.size()]);
			if (area == 0.0f)
				return;
			if (area < 0.0f)
				std::reverse(_points.begin(), _points.end());

			_out.startNewSubPath(_points[0].x, _points[0].y);
			for (size_t i = 1; i < _points.size(); ++i)
				_out.lineTo(_points[i].x, _points[i].y);
			_out.closeSubPath();
		}

		// A circle as four cubics, wound like addPolygon's polygons.
		void addCircle(CanvasPath& _out, const Point& _c, const float _r)
		{
			constexpr float k = 0.5522847498f;
			const float d = _r * k;
			_out.startNewSubPath(_c.x + _r, _c.y);
			_out.cubicTo(_c.x + _r, _c.y + d, _c.x + d, _c.y + _r, _c.x, _c.y + _r);
			_out.cubicTo(_c.x - d, _c.y + _r, _c.x - _r, _c.y + d, _c.x - _r, _c.y);
			_out.cubicTo(_c.x - _r, _c.y - d, _c.x - d, _c.y - _r, _c.x, _c.y - _r);
			_out.cubicTo(_c.x + d, _c.y - _r, _c.x + _r, _c.y - d, _c.x + _r, _c.y);
			_out.closeSubPath();
		}

		void addJoin(CanvasPath& _out, const Point& _v, const Point& _d0, const Point& _d1, const float _hw, const CanvasJoin _join)
		{
			const float turn = cross(_d0, _d1);
			const float dot = _d0.x * _d1.x + _d0.y * _d1.y;

			// straight on: the segments' quadrilaterals already meet
			if (std::abs(turn) < 1e-6f && dot > 0.0f)
				return;

			if (_join == CanvasJoin::Curved)
			{
				addCircle(_out, _v, _hw);
				return;
			}

			// the outer side is the one the path turns away from
			const float side = turn > 0.0f ? -1.0f : 1.0f;
			const Point n0{ -_d0.y * _hw * side, _d0.x * _hw * side };
			const Point n1{ -_d1.y * _hw * side, _d1.x * _hw * side };
			const auto a = add(_v, n0);
			const auto b = add(_v, n1);

			if (_join == CanvasJoin::Mitered && std::abs(turn) > 1e-6f)
			{
				// where the two outer edges meet
				const float t = cross(sub(b, a), _d1) / cross(_d0, _d1);
				const auto m = add(a, mul(_d0, t));
				if (length(sub(m, _v)) <= _hw * miterLimit())
				{
					addPolygon(_out, { _v, a, m, b });
					return;
				}
			}

			addPolygon(_out, { _v, a, b });
		}
	}

	std::vector<Element> expand(const CanvasPath& _path)
	{
		Builder b;
		for (const auto& c : _path.getCommands())
		{
			const auto* v = c.v;
			switch (c.op)
			{
			case CanvasPath::Op::MoveTo: b.move({ v[0], v[1] }); break;
			case CanvasPath::Op::LineTo: b.line({ v[0], v[1] }); break;
			case CanvasPath::Op::QuadTo: b.quad({ v[0], v[1] }, { v[2], v[3] }); break;
			case CanvasPath::Op::CubicTo: b.cubic({ v[0], v[1] }, { v[2], v[3] }, { v[4], v[5] }); break;
			case CanvasPath::Op::Close: b.close(); break;
			case CanvasPath::Op::Rect: b.rect(v[0], v[1], v[2], v[3]); break;
			case CanvasPath::Op::Arc: b.arc(v, c.newSubPath); break;
			}
		}
		return b.take();
	}

	void toPlutovg(const CanvasPath& _path, plutovg_path* _out, const float _dx, const float _dy)
	{
		bool closed = false;
		Point start;

		for (const auto& e : expand(_path))
		{
			// a segment after a close starts at the closed sub-path's start
			if (closed && e.op != Element::Op::Move && e.op != Element::Op::Close)
				plutovg_path_move_to(_out, start.x + _dx, start.y + _dy);

			switch (e.op)
			{
			case Element::Op::Move:
				plutovg_path_move_to(_out, e.p[0].x + _dx, e.p[0].y + _dy);
				start = e.p[0];
				break;
			case Element::Op::Line:
				plutovg_path_line_to(_out, e.p[0].x + _dx, e.p[0].y + _dy);
				break;
			case Element::Op::Quad:
				plutovg_path_quad_to(_out, e.p[0].x + _dx, e.p[0].y + _dy, e.p[1].x + _dx, e.p[1].y + _dy);
				break;
			case Element::Op::Cubic:
				plutovg_path_cubic_to(_out, e.p[0].x + _dx, e.p[0].y + _dy, e.p[1].x + _dx, e.p[1].y + _dy, e.p[2].x + _dx, e.p[2].y + _dy);
				break;
			case Element::Op::Close:
				plutovg_path_close(_out);
				break;
			}
			closed = e.op == Element::Op::Close;
		}
	}

	std::vector<Polyline> flatten(const CanvasPath& _path)
	{
		std::vector<Polyline> out;
		Point current, start;

		const auto append = [&](const Point& _p)
		{
			if (out.empty())
				out.push_back({ { current } });
			auto& pts = out.back().points;
			if (pts.empty() || pts.back().x != _p.x || pts.back().y != _p.y)
				pts.push_back(_p);
			current = _p;
		};

		bool closed = false;
		for (const auto& e : expand(_path))
		{
			if (closed && e.op != Element::Op::Move && e.op != Element::Op::Close)
			{
				out.push_back({ { start } });
				current = start;
			}

			switch (e.op)
			{
			case Element::Op::Move:
				out.push_back({ { e.p[0] } });
				current = start = e.p[0];
				break;
			case Element::Op::Line:
				append(e.p[0]);
				break;
			case Element::Op::Quad:
				{
					const auto p0 = current;
					const auto n = curveSteps(length(sub(e.p[0], p0)) + length(sub(e.p[1], e.p[0])));
					for (int i = 1; i <= n; ++i)
					{
						const float t = static_cast<float>(i) / n, u = 1.0f - t;
						append({ u * u * p0.x + 2 * u * t * e.p[0].x + t * t * e.p[1].x, u * u * p0.y + 2 * u * t * e.p[0].y + t * t * e.p[1].y });
					}
				}
				break;
			case Element::Op::Cubic:
				{
					const auto p0 = current;
					const auto n = curveSteps(length(sub(e.p[0], p0)) + length(sub(e.p[1], e.p[0])) + length(sub(e.p[2], e.p[1])));
					for (int i = 1; i <= n; ++i)
					{
						const float t = static_cast<float>(i) / n, u = 1.0f - t;
						const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
						append({ a * p0.x + b * e.p[0].x + c * e.p[1].x + d * e.p[2].x, a * p0.y + b * e.p[0].y + c * e.p[1].y + d * e.p[2].y });
					}
				}
				break;
			case Element::Op::Close:
				if (!out.empty())
					out.back().closed = true;
				current = start;
				break;
			}
			closed = e.op == Element::Op::Close;
		}
		return out;
	}

	CanvasRectI pathBounds(const CanvasPath& _path)
	{
		bool first = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		const auto extend = [&](const Point& _p)
		{
			if (first)
			{
				x0 = x1 = _p.x;
				y0 = y1 = _p.y;
				first = false;
				return;
			}
			x0 = std::min(x0, _p.x);
			x1 = std::max(x1, _p.x);
			y0 = std::min(y0, _p.y);
			y1 = std::max(y1, _p.y);
		};

		for (const auto& e : expand(_path))
		{
			switch (e.op)
			{
			case Element::Op::Move:
			case Element::Op::Line: extend(e.p[0]); break;
			case Element::Op::Quad: extend(e.p[0]); extend(e.p[1]); break;
			case Element::Op::Cubic: extend(e.p[0]); extend(e.p[1]); extend(e.p[2]); break;
			case Element::Op::Close: break;
			}
		}

		const auto ix0 = static_cast<int>(std::floor(x0));
		const auto iy0 = static_cast<int>(std::floor(y0));
		return { ix0, iy0, static_cast<int>(std::ceil(x1)) - ix0, static_cast<int>(std::ceil(y1)) - iy0 };
	}

	float miterLimit()
	{
		// a miter may reach 3 line widths past the corner along the line: tan(t/2) > 1/6
		static const float limit = std::sqrt(37.0f);
		return limit;
	}

	CanvasPath strokeOutline(const CanvasPath& _path, const CanvasStroke& _stroke)
	{
		CanvasPath out;
		const float hw = _stroke.width * 0.5f;
		if (!(hw > 0.0f))
			return out;

		for (auto poly : flatten(_path))
		{
			auto& pts = poly.points;
			if (poly.closed && pts.size() > 2 && pts.front().x == pts.back().x && pts.front().y == pts.back().y)
				pts.pop_back();
			if (pts.size() < 2)
				continue;

			const auto count = pts.size();
			const auto segments = poly.closed ? count : count - 1;

			std::vector<Point> dirs(segments);
			for (size_t i = 0; i < segments; ++i)
			{
				const auto d = sub(pts[(i + 1) % count], pts[i]);
				const auto len = length(d);
				dirs[i] = len > 0.0f ? mul(d, 1.0f / len) : Point{ 1.0f, 0.0f };
			}

			for (size_t i = 0; i < segments; ++i)
			{
				auto p0 = pts[i];
				auto p1 = pts[(i + 1) % count];
				const auto& d = dirs[i];

				// square caps extend the open ends by half the width
				if (!poly.closed && _stroke.cap == CanvasCap::Square)
				{
					if (i == 0)
						p0 = sub(p0, mul(d, hw));
					if (i == segments - 1)
						p1 = add(p1, mul(d, hw));
				}

				const Point n{ -d.y * hw, d.x * hw };
				addPolygon(out, { add(p0, n), add(p1, n), sub(p1, n), sub(p0, n) });
			}

			for (size_t i = poly.closed ? 0 : 1; i < (poly.closed ? segments : segments); ++i)
			{
				const auto prev = (i + segments - 1) % segments;
				addJoin(out, pts[i], dirs[prev], dirs[i], hw, _stroke.join);
			}

			if (!poly.closed && _stroke.cap == CanvasCap::Rounded)
			{
				addCircle(out, pts.front(), hw);
				addCircle(out, pts.back(), hw);
			}
		}
		return out;
	}

	std::vector<std::pair<float, uint32_t>> orderedStops(const CanvasLinearGradient& _gradient)
	{
		std::vector<std::pair<float, uint32_t>> colours;
		for (const auto& [offset, argb] : _gradient.stops)
		{
			if (offset <= 0.0f)
			{
				if (colours.empty())
					colours.push_back({ 0.0f, argb });
				else
					colours[0] = { 0.0f, argb };
				continue;
			}
			const auto pos = std::min(1.0f, offset);
			auto it = colours.begin();
			while (it != colours.end() && !(it->first > pos))
				++it;
			colours.insert(it, { pos, argb });
		}
		return colours;
	}

	uint32_t premultiply(const uint32_t _argb)
	{
		const auto a = _argb >> 24;
		if (a == 0xff)
			return _argb;
		if (a == 0)
			return 0;
		const auto r = (((_argb >> 16) & 0xff) * a + 0x7f) >> 8;
		const auto g = (((_argb >> 8) & 0xff) * a + 0x7f) >> 8;
		const auto b = ((_argb & 0xff) * a + 0x7f) >> 8;
		return (a << 24) | (r << 16) | (g << 8) | b;
	}

	std::vector<uint32_t> lookupTable(const CanvasLinearGradient& _gradient, const int _count)
	{
		std::vector<uint32_t> table(static_cast<size_t>(std::max(0, _count)), 0);
		const auto colours = orderedStops(_gradient);
		if (colours.empty() || _count <= 0)
			return table;

		// each channel moves towards the next stop by (i << 8) / steps 256ths
		const auto tween = [](const uint32_t _dst, const uint32_t _src, const uint32_t _amount)
		{
			auto even = _dst & 0x00ff00ffu;
			even += (((_src & 0x00ff00ffu) - even) * _amount) >> 8;
			even &= 0x00ff00ffu;
			auto odd = (_dst >> 8) & 0x00ff00ffu;
			odd += ((((_src >> 8) & 0x00ff00ffu) - odd) * _amount) >> 8;
			odd &= 0x00ff00ffu;
			return (odd << 8) | even;
		};

		int index = 0;
		for (size_t j = 0; j + 1 < colours.size(); ++j)
		{
			const auto& o = colours[j];
			const auto& p = colours[j + 1];
			const auto numToDo = static_cast<int>(std::nearbyint(static_cast<double>(p.first) * (_count - 1))) - index;
			for (int i = 0; i < numToDo && index < _count; ++i)
				table[static_cast<size_t>(index++)] = premultiply(tween(o.second, p.second, static_cast<uint32_t>((i << 8) / numToDo)));
		}

		std::fill(table.begin() + index, table.end(), premultiply(colours.back().second));
		return table;
	}
}
