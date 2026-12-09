#include "rmlLuaCanvas.h"

#include "rmlElemCanvas.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RmlUi/Core/Log.h"
#include "RmlUi/Lua/LuaType.h"
#include "RmlUi/Lua/Utilities.h"	// AddTypeToElementAsTable

#include "Lua/Element.h"			// ExtraInit<Element>, LuaType<Element> (from RmlUi/Source)

namespace Rml
{
	namespace Lua
	{
		// Lua-visible type names are derived from these aliases:
		//   Canvas         -> the <canvas> element, cast via Element.As.Canvas(el)
		//   CanvasContext  -> the 2D drawing context passed to the paint function
		//   CanvasGradient -> a gradient made by createLinearGradient / createRadialGradient
		//
		// Method functions receive their Lua arguments starting at stack index 1
		// (the LuaType thunk removes 'self' and passes it as the C++ pointer).
		// Property getters/setters are not thunked: self is at index 1, the
		// assigned value at index 2.
		using Canvas = juceRmlUi::ElemCanvas;
		using CanvasContext = juceRmlUi::Context2D;
		using CanvasGradient = juceRmlUi::CanvasGradient;
		using CanvasStyle = juceRmlUi::CanvasStyle;

		namespace
		{
			std::string trimmed(const std::string& _in)
			{
				const auto isSpace = [](const char _c) { return _c == ' ' || _c == '\t' || _c == '\n' || _c == '\r' || _c == '\f' || _c == '\v'; };
				size_t a = 0, b = _in.size();
				while (a < b && isSpace(_in[a]))
					++a;
				while (b > a && isSpace(_in[b - 1]))
					--b;
				return _in.substr(a, b - a);
			}

			uint32_t argb(const uint8_t _a, const uint8_t _r, const uint8_t _g, const uint8_t _b)
			{
				return static_cast<uint32_t>(_a) << 24 | static_cast<uint32_t>(_r) << 16 | static_cast<uint32_t>(_g) << 8 | _b;
			}

			int clamp255(const int _v) { return std::clamp(_v, 0, 255); }

			// ARGB
			std::optional<uint32_t> parseCssColour(const std::string& _in)
			{
				const auto s = trimmed(_in);

				if (!s.empty() && s[0] == '#')
				{
					const auto hex = s.substr(1);
					const auto v = static_cast<uint32_t>(juceRmlUi::canvasText::hexValue(hex));

					switch (hex.length())
					{
					case 3:	// #rgb
						{
							const auto r = static_cast<uint8_t>(((v >> 8) & 0xf) * 0x11);
							const auto g = static_cast<uint8_t>(((v >> 4) & 0xf) * 0x11);
							const auto b = static_cast<uint8_t>((v & 0xf) * 0x11);
							return argb(255, r, g, b);
						}
					case 6:	// #rrggbb
						return argb(255, static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v));
					case 8:	// #rrggbbaa
						return argb(static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8));
					default:
						return {};
					}
				}

				const auto startsWithRgb = s.size() >= 3 && std::tolower(static_cast<unsigned char>(s[0])) == 'r' &&
					std::tolower(static_cast<unsigned char>(s[1])) == 'g' && std::tolower(static_cast<unsigned char>(s[2])) == 'b';

				if (startsWithRgb)
				{
					const auto open = s.find('(');
					const auto close = s.rfind(')');
					if (open == std::string::npos || close == std::string::npos || close < open)
						return {};

					std::vector<std::string> parts;
					const auto inner = s.substr(open + 1, close - open - 1);
					size_t start = 0;
					while (true)
					{
						const auto comma = inner.find(',', start);
						parts.push_back(trimmed(inner.substr(start, comma == std::string::npos ? std::string::npos : comma - start)));
						if (comma == std::string::npos)
							break;
						start = comma + 1;
					}

					if (parts.size() < 3)
						return {};

					const auto r = static_cast<uint8_t>(clamp255(juceRmlUi::canvasText::intValue(parts[0])));
					const auto g = static_cast<uint8_t>(clamp255(juceRmlUi::canvasText::intValue(parts[1])));
					const auto b = static_cast<uint8_t>(clamp255(juceRmlUi::canvasText::intValue(parts[2])));
					const auto a = parts.size() >= 4
						? static_cast<uint8_t>(clamp255(juceRmlUi::canvasMath::roundToInt(juceRmlUi::canvasText::floatValue(parts[3]) * 255.0f)))
						: static_cast<uint8_t>(255);
					return argb(a, r, g, b);
				}

				return {};
			}

			std::string colourToCss(const uint32_t _argb)
			{
				const auto hex2 = [](const uint32_t _v)
				{
					char buf[3];
					std::snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned>(_v & 0xff));
					return std::string(buf);
				};
				auto out = "#" + hex2(_argb >> 16) + hex2(_argb >> 8) + hex2(_argb);
				if ((_argb >> 24) != 255)
					out += hex2(_argb >> 24);
				return out;
			}

			juceRmlUi::CanvasGraphics* gfx(const CanvasContext* _c) { return _c ? _c->graphics() : nullptr; }

			// The thunk removes self, but Lua still sees a method call and leaves self out when it numbers a bad
			// argument: luaL_check*(L, 1) would blame self, and every other check would name the argument before. So
			// report the index one up, the right number for ctx:f(...) and for ctx.f(ctx, ...) alike, and take the
			// type from where the value is
			int typeError(lua_State* L, const int _index, const int _type)
			{
				const auto* message = lua_pushfstring(L, "%s expected, got %s", lua_typename(L, _type),
					luaL_typename(L, _index));
				return luaL_argerror(L, _index + 1, message);
			}

			float numberArg(lua_State* L, const int _index)
			{
				int isNumber = 0;
				const auto value = lua_tonumberx(L, _index, &isNumber);
				if (!isNumber)
					typeError(L, _index, LUA_TNUMBER);
				return static_cast<float>(value);
			}

			const char* stringArg(lua_State* L, const int _index)
			{
				const auto* text = lua_tostring(L, _index);
				if (!text)
					typeError(L, _index, LUA_TSTRING);
				return text;
			}

			// HTML5 rectangles may have a negative width or height
			juceRmlUi::CanvasRect rectArgs(lua_State* L, const int _first)
			{
				const auto x = numberArg(L, _first);
				const auto y = numberArg(L, _first + 1);
				const auto w = numberArg(L, _first + 2);
				const auto h = numberArg(L, _first + 3);
				// the rectangle between the two corners, whatever their order
				const auto x2 = x + w;
				const auto y2 = y + h;
				return { std::min(x, x2), std::min(y, y2), std::abs(x2 - x), std::abs(y2 - y) };
			}

			// each edge rounded to the nearest integer
			juceRmlUi::CanvasRectI nearestIntEdges(const juceRmlUi::CanvasRect& _r)
			{
				const auto x1 = juceRmlUi::canvasMath::roundToInt(_r.x);
				const auto y1 = juceRmlUi::canvasMath::roundToInt(_r.y);
				const auto x2 = juceRmlUi::canvasMath::roundToInt(_r.x + _r.width);
				const auto y2 = juceRmlUi::canvasMath::roundToInt(_r.y + _r.height);
				return { x1, y1, x2 - x1, y2 - y1 };
			}

			juceRmlUi::CanvasRectI intersection(const juceRmlUi::CanvasRectI& _a, const juceRmlUi::CanvasRectI& _b)
			{
				const auto x1 = std::max(_a.x, _b.x);
				const auto y1 = std::max(_a.y, _b.y);
				const auto x2 = std::min(_a.x + _a.width, _b.x + _b.width);
				const auto y2 = std::min(_a.y + _a.height, _b.y + _b.height);
				if (x2 <= x1 || y2 <= y1)
					return {};
				return { x1, y1, x2 - x1, y2 - y1 };
			}

			constexpr float g_halfPi = static_cast<float>(3.141592653589793238 / 2.0);
			constexpr float g_twoPi = static_cast<float>(3.141592653589793238 * 2.0);

			// HTML5 measures angles from the +x axis (3 o'clock), juce's
			// addCentredArc from 12 o'clock; both go clockwise in screen space.
			void addArc(CanvasContext* _c, const float _x, const float _y, const float _rx, const float _ry, const float _rot, const float _a0, const float _a1, const bool _ccw)
			{
				const auto quarter = g_halfPi;
				auto from = _a0 + quarter;
				auto to = _a1 + quarter;

				if (_ccw)
					std::swap(from, to);
				while (to < from)
					to += g_twoPi;

				const bool startNew = !_c->pathStarted();
				_c->path().addCentredArc(_x, _y, _rx, _ry, _rot, from, to, startNew);
				_c->pathStarted() = true;
			}

			// needs at least one stop
			juceRmlUi::CanvasLinearGradient toLinearGradient(const CanvasGradient::Data& _d)
			{
				juceRmlUi::CanvasLinearGradient g;
				g.x1 = _d.start.x;
				g.y1 = _d.start.y;
				g.x2 = _d.end.x;
				g.y2 = _d.end.y;

				// a stop at 0 and at 1 always: HTML5 extends the first and the last stop to the ends
				g.stops.emplace_back(0.0f, _d.stops.front().second);
				for (const auto& stop : _d.stops)
					g.stops.push_back(stop);
				g.stops.emplace_back(1.0f, _d.stops.back().second);
				return g;
			}

			// An HTML5 radial gradient runs between two circles: a pixel takes the colour at the largest w for which the
			// circle interpolated between them has a positive radius and passes through the pixel, and stays transparent
			// if there is none. The drawing surfaces only know gradients around one centre, so the colours are computed
			// here, from the surface's own gradient interpolation.
			juceRmlUi::CanvasImage renderRadialGradient(const juceRmlUi::CanvasGraphics& _g, const CanvasGradient::Data& _d, const juceRmlUi::CanvasRectI& _area)
			{
				constexpr int lutSize = 1024;
				const auto lut = _g.createGradientLookupTable(toLinearGradient(_d), lutSize);

				juceRmlUi::CanvasImage image;
				image.width = _area.width;
				image.height = _area.height;
				image.pixels.assign(static_cast<size_t>(_area.width) * _area.height, 0);

				const double cx = _d.end.x - _d.start.x;
				const double cy = _d.end.y - _d.start.y;
				const double r0 = _d.startRadius;
				const double dr = _d.endRadius - _d.startRadius;
				const double a = cx * cx + cy * cy - dr * dr;

				for (int y = 0; y < _area.height; ++y)
				{
					const double py = _area.y + y + 0.5 - _d.start.y;

					for (int x = 0; x < _area.width; ++x)
					{
						const double px = _area.x + x + 0.5 - _d.start.x;

						// |p - w*c| = r0 + w*dr  ->  a*w^2 - 2*b*w + c = 0
						const double b = px * cx + py * cy + r0 * dr;
						const double c = px * px + py * py - r0 * r0;

						double w;

						if (std::abs(a) < 1e-9)
						{
							if (b == 0.0)
								continue;
							w = c / (2.0 * b);
						}
						else
						{
							const double discriminant = b * b - a * c;
							if (discriminant < 0.0)
								continue;
							const double root = std::sqrt(discriminant);
							const double w0 = (b - root) / a;
							const double w1 = (b + root) / a;
							w = std::max(w0, w1);
							if (r0 + w * dr <= 0.0)
								w = std::min(w0, w1);
						}

						if (r0 + w * dr <= 0.0)
							continue;

						const auto index = juceRmlUi::canvasMath::roundToInt(std::clamp(w, 0.0, 1.0) * (lutSize - 1));
						image.pixels[static_cast<size_t>(y) * _area.width + x] = lut[static_cast<size_t>(index)];
					}
				}

				return image;
			}

			// Makes the style the fill of the graphics for the given area. Returns false if it paints nothing.
			bool setFill(juceRmlUi::CanvasGraphics& _g, const juceRmlUi::CanvasRectI& _area, const CanvasStyle& _style)
			{
				if (!_style.gradient)
				{
					_g.setColour(_style.colour);
					return true;
				}

				const auto& d = *_style.gradient;

				// HTML5 paints nothing with a gradient that has no stops or no extent
				if (d.stops.empty())
					return false;

				if (!d.radial)
				{
					if (d.start == d.end)
						return false;
					_g.setLinearGradient(toLinearGradient(d));
					return true;
				}

				if (d.start == d.end && d.startRadius == d.endRadius)
					return false;

				_g.setImageFill(renderRadialGradient(_g, d, _area), static_cast<float>(_area.x), static_cast<float>(_area.y));
				return true;
			}

			void fillShape(const CanvasContext* _c, const juceRmlUi::CanvasPath& _shape, const CanvasStyle& _style)
			{
				auto* g = gfx(_c);
				if (!g)
					return;

				const auto area = intersection(g->getPathBounds(_shape), g->getClipBounds());
				if (area.isEmpty() || !setFill(*g, area, _style))
					return;

				g->fillPath(_shape);
			}

			void strokeShape(const CanvasContext* _c, const juceRmlUi::CanvasPath& _shape)
			{
				auto* g = gfx(_c);
				if (!g)
					return;

				const auto outline = g->createStrokedPath(_shape, { _c->lineWidth, _c->lineJoin, _c->lineCap });
				fillShape(_c, outline, _c->strokeStyle);
			}

			constexpr std::pair<const char*, juceRmlUi::CanvasJoin> g_lineJoins[] =
			{
				{ "miter", juceRmlUi::CanvasJoin::Mitered },
				{ "round", juceRmlUi::CanvasJoin::Curved },
				{ "bevel", juceRmlUi::CanvasJoin::Beveled },
			};

			constexpr std::pair<const char*, juceRmlUi::CanvasCap> g_lineCaps[] =
			{
				{ "butt", juceRmlUi::CanvasCap::Butt },
				{ "round", juceRmlUi::CanvasCap::Rounded },
				{ "square", juceRmlUi::CanvasCap::Square },
			};

			template <typename Names, typename T>
			void pushName(lua_State* L, const Names& _names, const T _value)
			{
				for (const auto& [name, value] : _names)
				{
					if (value == _value)
					{
						lua_pushstring(L, name);
						return;
					}
				}
				lua_pushnil(L);
			}

			// HTML5 ignores a value that is none of the names
			template <typename Names, typename T>
			void setFromName(lua_State* L, const Names& _names, T& _value)
			{
				if (lua_type(L, 2) != LUA_TSTRING)
					return;

				const auto* text = lua_tostring(L, 2);

				for (const auto& [name, value] : _names)
				{
					if (std::strcmp(text, name) == 0)
						_value = value;
				}
			}
		}

		// ---------------------------------------------------------------------
		// CanvasGradient (HTML5 CanvasGradient); method args start at stack index 1
		// ---------------------------------------------------------------------

		int CanvasGradientaddColorStop(lua_State* L, CanvasGradient* gradient)
		{
			const auto offset = numberArg(L, 1);
			const auto* text = stringArg(L, 2);

			// HTML5 throws for both
			if (!(offset >= 0.0f && offset <= 1.0f))
				return luaL_error(L, "addColorStop: offset %f is outside of 0..1", static_cast<double>(offset));

			const auto colour = parseCssColour(text);
			if (!colour)
				return luaL_error(L, "addColorStop: '%s' is not a colour", text);

			auto& stops = gradient->data->stops;
			const auto pos = std::upper_bound(stops.begin(), stops.end(), offset, [](const float _offset, const auto& _stop)
			{
				return _offset < _stop.first;
			});
			stops.insert(pos, { offset, *colour });
			return 0;
		}

		RegType<CanvasGradient> CanvasGradientMethods[] = {
			RMLUI_LUAMETHOD(CanvasGradient, addColorStop),
			{ nullptr, nullptr },
		};

		luaL_Reg CanvasGradientGetters[] = { { nullptr, nullptr } };
		luaL_Reg CanvasGradientSetters[] = { { nullptr, nullptr } };

		template <>
		void ExtraInit<CanvasGradient>(lua_State*, int)
		{
		}
		RMLUI_LUATYPE_DEFINE(CanvasGradient)

		namespace
		{
			int pushGradient(lua_State* L, const std::shared_ptr<CanvasGradient::Data>& _data)
			{
				auto* gradient = new CanvasGradient();
				gradient->data = _data;
				LuaType<CanvasGradient>::push(L, gradient, true);
				return 1;
			}

			int pushStyle(lua_State* L, const CanvasStyle& _style)
			{
				if (_style.gradient)
					return pushGradient(L, _style.gradient);

				lua_pushstring(L, colourToCss(_style.colour).c_str());
				return 1;
			}

			// HTML5 ignores a value that is neither a colour nor a gradient
			void setStyle(lua_State* L, CanvasStyle& _style)
			{
				if (const auto* gradient = static_cast<CanvasGradient**>(luaL_testudata(L, 2, GetTClassName<CanvasGradient>())))
				{
					_style.gradient = (*gradient)->data;
					return;
				}

				if (lua_type(L, 2) != LUA_TSTRING)
					return;

				if (const auto colour = parseCssColour(lua_tostring(L, 2)))
				{
					_style.colour = *colour;
					_style.gradient.reset();
				}
			}
		}

		// ---------------------------------------------------------------------
		// CanvasContext (HTML5 CanvasRenderingContext2D subset)
		// method args start at stack index 1
		// ---------------------------------------------------------------------

		int CanvasContextfillRect(lua_State* L, CanvasContext* c)
		{
			juceRmlUi::CanvasPath shape;
			const auto r = rectArgs(L, 1);
			shape.addRectangle(r.x, r.y, r.width, r.height);
			fillShape(c, shape, c->fillStyle);
			return 0;
		}

		int CanvasContextstrokeRect(lua_State* L, CanvasContext* c)
		{
			juceRmlUi::CanvasPath shape;
			const auto r = rectArgs(L, 1);
			shape.addRectangle(r.x, r.y, r.width, r.height);
			strokeShape(c, shape);
			return 0;
		}

		int CanvasContextclearRect(lua_State* L, CanvasContext* c)
		{
			const auto area = nearestIntEdges(rectArgs(L, 1));

			auto* g = gfx(c);
			if (!g)
				return 0;

			// HTML5 sets the pixels inside the clip to transparent black, which no blending fill does
			g->clearRect(area);
			return 0;
		}

		int CanvasContextbeginPath(lua_State*, CanvasContext* c)
		{
			if (c)
			{
				c->path().clear();
				c->pathStarted() = false;
			}
			return 0;
		}

		int CanvasContextclosePath(lua_State*, CanvasContext* c)
		{
			if (c && c->pathStarted())
				c->path().closeSubPath();
			return 0;
		}

		int CanvasContextmoveTo(lua_State* L, CanvasContext* c)
		{
			if (!c)
				return 0;
			const auto x = numberArg(L, 1);
			const auto y = numberArg(L, 2);
			c->path().startNewSubPath(x, y);
			c->pathStarted() = true;
			return 0;
		}

		int CanvasContextlineTo(lua_State* L, CanvasContext* c)
		{
			if (!c)
				return 0;
			const auto x = numberArg(L, 1);
			const auto y = numberArg(L, 2);
			if (!c->pathStarted())
				c->path().startNewSubPath(x, y);	// HTML5: lineTo with no current point acts as moveTo
			else
				c->path().lineTo(x, y);
			c->pathStarted() = true;
			return 0;
		}

		int CanvasContextrect(lua_State* L, CanvasContext* c)
		{
			if (!c)
				return 0;
			const auto x = numberArg(L, 1);
			const auto y = numberArg(L, 2);
			const auto w = numberArg(L, 3);
			const auto h = numberArg(L, 4);
			c->path().addRectangle(x, y, w, h);
			c->pathStarted() = true;
			return 0;
		}

		int CanvasContextarc(lua_State* L, CanvasContext* c)
		{
			if (!c)
				return 0;
			const auto x = numberArg(L, 1);
			const auto y = numberArg(L, 2);
			const auto r = numberArg(L, 3);
			const auto a0 = numberArg(L, 4);
			const auto a1 = numberArg(L, 5);
			const bool ccw = lua_gettop(L) >= 6 && lua_toboolean(L, 6) != 0;
			addArc(c, x, y, r, r, 0.0f, a0, a1, ccw);
			return 0;
		}

		int CanvasContextellipse(lua_State* L, CanvasContext* c)
		{
			if (!c)
				return 0;
			const auto x = numberArg(L, 1);
			const auto y = numberArg(L, 2);
			const auto rx = numberArg(L, 3);
			const auto ry = numberArg(L, 4);
			const auto rot = numberArg(L, 5);
			const auto a0 = numberArg(L, 6);
			const auto a1 = numberArg(L, 7);
			const bool ccw = lua_gettop(L) >= 8 && lua_toboolean(L, 8) != 0;
			addArc(c, x, y, rx, ry, rot, a0, a1, ccw);
			return 0;
		}

		int CanvasContextfill(lua_State*, CanvasContext* c)
		{
			fillShape(c, c->path(), c->fillStyle);
			return 0;
		}

		int CanvasContextstroke(lua_State*, CanvasContext* c)
		{
			strokeShape(c, c->path());
			return 0;
		}

		// lasts until the paint function returns
		int CanvasContextclip(lua_State*, CanvasContext* c)
		{
			if (auto* g = gfx(c))
				g->reduceClipRegion(c->path());
			return 0;
		}

		int CanvasContextcreateLinearGradient(lua_State* L, CanvasContext*)
		{
			const auto x0 = numberArg(L, 1);
			const auto y0 = numberArg(L, 2);
			const auto x1 = numberArg(L, 3);
			const auto y1 = numberArg(L, 4);

			auto data = std::make_shared<CanvasGradient::Data>();
			data->start = { x0, y0 };
			data->end = { x1, y1 };
			return pushGradient(L, data);
		}

		int CanvasContextcreateRadialGradient(lua_State* L, CanvasContext*)
		{
			const auto x0 = numberArg(L, 1);
			const auto y0 = numberArg(L, 2);
			const auto r0 = numberArg(L, 3);
			const auto x1 = numberArg(L, 4);
			const auto y1 = numberArg(L, 5);
			const auto r1 = numberArg(L, 6);

			// HTML5 throws
			if (r0 < 0.0f || r1 < 0.0f)
				return luaL_error(L, "createRadialGradient: a radius is negative");

			auto data = std::make_shared<CanvasGradient::Data>();
			data->radial = true;
			data->start = { x0, y0 };
			data->end = { x1, y1 };
			data->startRadius = r0;
			data->endRadius = r1;
			return pushGradient(L, data);
		}

		// getters / setters (dot-syntax properties): self at 1, value at 2

		int CanvasContextGetAttrfillStyle(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			return pushStyle(L, c->fillStyle);
		}
		int CanvasContextSetAttrfillStyle(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			setStyle(L, c->fillStyle);
			return 0;
		}

		int CanvasContextGetAttrstrokeStyle(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			return pushStyle(L, c->strokeStyle);
		}
		int CanvasContextSetAttrstrokeStyle(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			setStyle(L, c->strokeStyle);
			return 0;
		}

		int CanvasContextGetAttrlineWidth(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			lua_pushnumber(L, c->lineWidth);
			return 1;
		}
		int CanvasContextSetAttrlineWidth(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			const auto width = luaL_checknumber(L, 2);
			// HTML5 ignores zero, negative, infinite and NaN widths
			if (width > 0.0 && std::isfinite(width))
				c->lineWidth = static_cast<float>(width);
			return 0;
		}

		int CanvasContextGetAttrlineJoin(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			pushName(L, g_lineJoins, c->lineJoin);
			return 1;
		}
		int CanvasContextSetAttrlineJoin(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			setFromName(L, g_lineJoins, c->lineJoin);
			return 0;
		}

		int CanvasContextGetAttrlineCap(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			pushName(L, g_lineCaps, c->lineCap);
			return 1;
		}
		int CanvasContextSetAttrlineCap(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			setFromName(L, g_lineCaps, c->lineCap);
			return 0;
		}

		int CanvasContextGetAttrcanvas(lua_State* L);	// needs the Canvas type, defined below

		RegType<CanvasContext> CanvasContextMethods[] = {
			RMLUI_LUAMETHOD(CanvasContext, fillRect),
			RMLUI_LUAMETHOD(CanvasContext, strokeRect),
			RMLUI_LUAMETHOD(CanvasContext, clearRect),
			RMLUI_LUAMETHOD(CanvasContext, beginPath),
			RMLUI_LUAMETHOD(CanvasContext, closePath),
			RMLUI_LUAMETHOD(CanvasContext, moveTo),
			RMLUI_LUAMETHOD(CanvasContext, lineTo),
			RMLUI_LUAMETHOD(CanvasContext, rect),
			RMLUI_LUAMETHOD(CanvasContext, arc),
			RMLUI_LUAMETHOD(CanvasContext, ellipse),
			RMLUI_LUAMETHOD(CanvasContext, fill),
			RMLUI_LUAMETHOD(CanvasContext, stroke),
			RMLUI_LUAMETHOD(CanvasContext, clip),
			RMLUI_LUAMETHOD(CanvasContext, createLinearGradient),
			RMLUI_LUAMETHOD(CanvasContext, createRadialGradient),
			{ nullptr, nullptr },
		};

		luaL_Reg CanvasContextGetters[] = {
			RMLUI_LUAGETTER(CanvasContext, fillStyle),
			RMLUI_LUAGETTER(CanvasContext, strokeStyle),
			RMLUI_LUAGETTER(CanvasContext, lineWidth),
			RMLUI_LUAGETTER(CanvasContext, lineJoin),
			RMLUI_LUAGETTER(CanvasContext, lineCap),
			RMLUI_LUAGETTER(CanvasContext, canvas),
			{ nullptr, nullptr },
		};

		luaL_Reg CanvasContextSetters[] = {
			RMLUI_LUASETTER(CanvasContext, fillStyle),
			RMLUI_LUASETTER(CanvasContext, strokeStyle),
			RMLUI_LUASETTER(CanvasContext, lineWidth),
			RMLUI_LUASETTER(CanvasContext, lineJoin),
			RMLUI_LUASETTER(CanvasContext, lineCap),
			{ nullptr, nullptr },
		};

		template <>
		void ExtraInit<CanvasContext>(lua_State*, int)
		{
		}
		RMLUI_LUATYPE_DEFINE(CanvasContext)

		// ---------------------------------------------------------------------
		// Canvas element (extends Element); method args start at stack index 1
		// ---------------------------------------------------------------------

		namespace
		{
			// Owns the referenced Lua paint function and the drawing context for
			// one canvas; unrefs the function when the canvas (and thus its
			// repaint callback) is destroyed.
			struct CanvasPaintState
			{
				lua_State* L;
				int ref;
				CanvasContext ctx;

				CanvasPaintState(lua_State* _L, const int _ref, Canvas* _canvas) : L(_L), ref(_ref), ctx(_canvas) {}
				~CanvasPaintState()
				{
					if (ref != LUA_NOREF)
						luaL_unref(L, LUA_REGISTRYINDEX, ref);
				}

				void paint(juceRmlUi::CanvasGraphics& _g)
				{
					ctx.begin(_g);
					lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
					LuaType<CanvasContext>::push(L, &ctx, false);
					if (lua_pcall(L, 1, 0, 0) != 0)
					{
						Log::Message(Log::LT_WARNING, "Canvas paint function error: %s", lua_tostring(L, -1));
						lua_pop(L, 1);
					}
					ctx.end();
				}
			};
		}

		int CanvassetPaintFunction(lua_State* L, Canvas* canvas)
		{
			RMLUI_CHECK_OBJ(canvas);
			if (!lua_isfunction(L, 1))
				return typeError(L, 1, LUA_TFUNCTION);

			lua_pushvalue(L, 1);
			const int ref = luaL_ref(L, LUA_REGISTRYINDEX);

			auto state = std::make_shared<CanvasPaintState>(L, ref, canvas);

			// Default to a fresh frame each paint; authors can opt into a
			// persistent canvas via setClearEveryFrame(false).
			canvas->setClearEveryFrame(true);
			canvas->setRepaintGraphicsCallback([state](juceRmlUi::CanvasGraphics& _g) { state->paint(_g); });
			return 0;
		}

		int Canvasrepaint(lua_State* L, Canvas* canvas)
		{
			RMLUI_CHECK_OBJ(canvas);
			canvas->repaint();
			return 0;
		}

		int CanvassetClearEveryFrame(lua_State* L, Canvas* canvas)
		{
			RMLUI_CHECK_OBJ(canvas);
			canvas->setClearEveryFrame(RMLUI_CHECK_BOOL(L, 1));
			return 0;
		}

		RegType<Canvas> CanvasMethods[] = {
			RMLUI_LUAMETHOD(Canvas, setPaintFunction),
			RMLUI_LUAMETHOD(Canvas, repaint),
			RMLUI_LUAMETHOD(Canvas, setClearEveryFrame),
			{ nullptr, nullptr },
		};

		luaL_Reg CanvasGetters[] = { { nullptr, nullptr } };
		luaL_Reg CanvasSetters[] = { { nullptr, nullptr } };

		template <>
		void ExtraInit<Canvas>(lua_State* L, const int metatable_index)
		{
			// inherit from Element
			ExtraInit<Element>(L, metatable_index);
			LuaType<Element>::_regfunctions(L, metatable_index, metatable_index - 1);
			AddTypeToElementAsTable<Canvas>(L);
		}
		RMLUI_LUATYPE_DEFINE(Canvas)

		// HTML5 ctx.canvas, the element the context draws on
		int CanvasContextGetAttrcanvas(lua_State* L)
		{
			auto* c = LuaType<CanvasContext>::check(L, 1);
			RMLUI_CHECK_OBJ(c);
			LuaType<Canvas>::push(L, c->canvas(), false);
			return 1;
		}
	}
}

namespace juceRmlUi
{
	void registerCanvasLua(lua_State* _L)
	{
		if (!_L)
			return;
		Rml::Lua::LuaType<ElemCanvas>::Register(_L);
		Rml::Lua::LuaType<Context2D>::Register(_L);
		Rml::Lua::LuaType<CanvasGradient>::Register(_L);
	}
}
