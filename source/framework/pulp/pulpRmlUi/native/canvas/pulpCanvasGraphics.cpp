// The Pulp build's CanvasGraphics: draws into a CanvasRaster with plutovg (MIT, built
// by source/3rdparty/lunasvg).
//
// The raster is premultiplied RGBA bytes; plutovg draws native-endian 0xAARRGGBB words,
// which are BGRA bytes on a little-endian machine. Every colour handed to plutovg has
// its red and blue swapped instead, so plutovg's blending (the same arithmetic on red
// and blue) leaves RGBA bytes in the raster and the pixels never need converting.

#include "canvasGeometry.h"

#include "juceRmlUi/rmlCanvasGraphics.h"

#include "pulpCanvasGraphicsFactory.h"
#include "pulpCanvasRaster.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>
#include <vector>

#include "plutovg.h"

static_assert(std::endian::native == std::endian::little, "the red/blue swap assumes little-endian words");

namespace juceRmlUi
{
	namespace
	{
		plutovg_color_t swappedColour(const uint32_t _argb)
		{
			return { static_cast<float>(_argb & 0xff) / 255.0f,
				static_cast<float>((_argb >> 8) & 0xff) / 255.0f,
				static_cast<float>((_argb >> 16) & 0xff) / 255.0f,
				static_cast<float>(_argb >> 24) / 255.0f };
		}

		// 0xAARRGGBB to the word plutovg writes as R, G, B, A bytes
		uint32_t swapRedBlue(const uint32_t _argb)
		{
			return (_argb & 0xff00ff00u) | ((_argb >> 16) & 0xffu) | ((_argb & 0xffu) << 16);
		}

		struct SurfaceDeleter
		{
			void operator()(plutovg_surface_t* _s) const { plutovg_surface_destroy(_s); }
		};
		using SurfacePtr = std::shared_ptr<plutovg_surface_t>;

		struct PathDeleter
		{
			void operator()(plutovg_path_t* _p) const { plutovg_path_destroy(_p); }
		};
		using PathPtr = std::unique_ptr<plutovg_path_t, PathDeleter>;

		CanvasRectI intersect(const CanvasRectI& _a, const CanvasRectI& _b)
		{
			const auto x0 = std::max(_a.x, _b.x);
			const auto y0 = std::max(_a.y, _b.y);
			const auto x1 = std::min(_a.x + _a.width, _b.x + _b.width);
			const auto y1 = std::min(_a.y + _a.height, _b.y + _b.height);
			if (x1 <= x0 || y1 <= y0)
				return { x0, y0, 0, 0 };
			return { x0, y0, x1 - x0, y1 - y0 };
		}

		class PulpCanvasGraphics final : public CanvasGraphics
		{
		public:
			explicit PulpCanvasGraphics(CanvasRaster& _raster) : m_raster(_raster)
			{
				m_state.clip = { 0, 0, _raster.width(), _raster.height() };
				if (_raster.width() <= 0 || _raster.height() <= 0)
					return;
				m_surface = plutovg_surface_create_for_data(_raster.data(), _raster.width(), _raster.height(), _raster.width() * 4);
				m_canvas = plutovg_canvas_create(m_surface);
				plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_NON_ZERO);
			}

			~PulpCanvasGraphics() override
			{
				if (m_canvas)
					plutovg_canvas_destroy(m_canvas);
				if (m_surface)
					plutovg_surface_destroy(m_surface);
			}

			PulpCanvasGraphics(const PulpCanvasGraphics&) = delete;
			PulpCanvasGraphics& operator=(const PulpCanvasGraphics&) = delete;

			int getWidth() const override { return m_raster.width(); }
			int getHeight() const override { return m_raster.height(); }

			void setColour(const uint32_t _argb) override
			{
				m_state.fill = Fill{};
				m_state.fill.argb = _argb;
			}

			void setLinearGradient(const CanvasLinearGradient& _gradient) override
			{
				m_state.fill = Fill{};
				m_state.fill.kind = Fill::Kind::Linear;
				m_state.fill.linear = _gradient;
			}

			void setImageFill(const CanvasImage& _image, const float _offsetX, const float _offsetY) override
			{
				m_state.fill = Fill{};
				m_state.fill.kind = Fill::Kind::Image;
				m_state.fill.offsetX = _offsetX;
				m_state.fill.offsetY = _offsetY;

				if (_image.width <= 0 || _image.height <= 0)
					return;

				// copied: the image may go away before the fill is used
				auto* s = plutovg_surface_create(_image.width, _image.height);
				if (!s)
					return;
				auto* data = plutovg_surface_get_data(s);
				const auto stride = plutovg_surface_get_stride(s);
				for (int y = 0; y < _image.height; ++y)
				{
					auto* row = reinterpret_cast<uint32_t*>(data + static_cast<size_t>(y) * stride);
					for (int x = 0; x < _image.width; ++x)
						row[x] = swapRedBlue(_image.pixels[static_cast<size_t>(y) * _image.width + x]);
				}
				m_state.fill.image = SurfacePtr(s, SurfaceDeleter());
			}

			void fillAll() override
			{
				if (!m_canvas || !applyFill(userArea(-m_state.tx, -m_state.ty, getWidth() - m_state.tx, getHeight() - m_state.ty)))
					return;
				plutovg_canvas_fill_rect(m_canvas, -m_state.tx, -m_state.ty, static_cast<float>(getWidth()), static_cast<float>(getHeight()));
			}

			void fillAll(const uint32_t _argb) override
			{
				if (!m_canvas)
					return;
				const auto c = swappedColour(_argb);
				plutovg_canvas_set_rgba(m_canvas, c.r, c.g, c.b, c.a);
				plutovg_canvas_fill_rect(m_canvas, -m_state.tx, -m_state.ty, static_cast<float>(getWidth()), static_cast<float>(getHeight()));
			}

			void fillRect(const CanvasRect& _r) override
			{
				if (!m_canvas || !applyFill(userArea(_r.x, _r.y, _r.x + _r.width, _r.y + _r.height)))
					return;
				plutovg_canvas_fill_rect(m_canvas, _r.x, _r.y, _r.width, _r.height);
			}

			void fillRect(const CanvasRectI& _r) override
			{
				if (!m_canvas || !applyFill(userArea(static_cast<float>(_r.x), static_cast<float>(_r.y), static_cast<float>(_r.x + _r.width), static_cast<float>(_r.y + _r.height))))
					return;
				plutovg_canvas_fill_rect(m_canvas, static_cast<float>(_r.x), static_cast<float>(_r.y), static_cast<float>(_r.width), static_cast<float>(_r.height));
			}

			void fillEllipse(const CanvasRect& _b) override
			{
				if (!m_canvas || !applyFill(userArea(_b.x, _b.y, _b.x + _b.width, _b.y + _b.height)))
					return;
				PathPtr p(plutovg_path_create());
				plutovg_path_add_ellipse(p.get(), _b.x + _b.width * 0.5f, _b.y + _b.height * 0.5f, _b.width * 0.5f, _b.height * 0.5f);
				plutovg_canvas_fill_path(m_canvas, p.get());
			}

			void drawLine(const float _x1, const float _y1, const float _x2, const float _y2) override
			{
				drawLine(_x1, _y1, _x2, _y2, 1.0f);
			}

			void drawLine(const float _x1, const float _y1, const float _x2, const float _y2, const float _thickness) override
			{
				// a quadrilateral the thickness wide, ends cut square at the end points
				const float dx = _x2 - _x1, dy = _y2 - _y1;
				const float len = std::sqrt(dx * dx + dy * dy);
				if (!(len > 0.0f) || !(_thickness > 0.0f))
					return;
				const float nx = -dy / len * _thickness * 0.5f;
				const float ny = dx / len * _thickness * 0.5f;

				CanvasPath quad;
				quad.startNewSubPath(_x1 + nx, _y1 + ny);
				quad.lineTo(_x2 + nx, _y2 + ny);
				quad.lineTo(_x2 - nx, _y2 - ny);
				quad.lineTo(_x1 - nx, _y1 - ny);
				quad.closeSubPath();
				fillPath(quad);
			}

			void fillPath(const CanvasPath& _path) override { fillPath(_path, 0.0f, 0.0f); }

			void fillPath(const CanvasPath& _path, const float _dx, const float _dy) override
			{
				if (!m_canvas || _path.isEmpty())
					return;
				const auto bounds = canvasImpl::pathBounds(_path);
				if (!applyFill(userArea(bounds.x + _dx, bounds.y + _dy, bounds.x + bounds.width + _dx, bounds.y + bounds.height + _dy)))
					return;
				PathPtr p(plutovg_path_create());
				canvasImpl::toPlutovg(_path, p.get(), _dx, _dy);
				plutovg_canvas_fill_path(m_canvas, p.get());
			}

			void strokePath(const CanvasPath& _path, const CanvasStroke& _stroke) override
			{
				fillPath(canvasImpl::strokeOutline(_path, _stroke));
			}

			void writePixels(const CanvasImage& _image) override
			{
				const int w = std::min(_image.width, getWidth());
				const int h = std::min(_image.height, getHeight());
				auto* bytes = m_raster.data();
				for (int y = 0; y < h; ++y)
				{
					for (int x = 0; x < w; ++x)
					{
						const auto p = _image.pixels[static_cast<size_t>(y) * _image.width + x];
						auto* q = bytes + (static_cast<size_t>(y) * getWidth() + x) * 4;
						q[0] = static_cast<uint8_t>(p >> 16);
						q[1] = static_cast<uint8_t>(p >> 8);
						q[2] = static_cast<uint8_t>(p);
						q[3] = static_cast<uint8_t>(p >> 24);
					}
				}
			}

			void clearRect(const CanvasRectI& _r) override
			{
				if (!m_canvas || _r.isEmpty())
					return;
				plutovg_canvas_save(m_canvas);
				plutovg_canvas_set_operator(m_canvas, PLUTOVG_OPERATOR_CLEAR);
				plutovg_canvas_fill_rect(m_canvas, static_cast<float>(_r.x), static_cast<float>(_r.y), static_cast<float>(_r.width), static_cast<float>(_r.height));
				plutovg_canvas_restore(m_canvas);
			}

			void clear() override { m_raster.clear(); }

			void saveState() override
			{
				m_stack.push_back(m_state);
				if (m_canvas)
					plutovg_canvas_save(m_canvas);
			}

			void restoreState() override
			{
				if (m_stack.empty())
					return;
				m_state = m_stack.back();
				m_stack.pop_back();
				if (m_canvas)
					plutovg_canvas_restore(m_canvas);
			}

			void reduceClipRegion(const CanvasPath& _path) override
			{
				if (!m_canvas)
					return;
				PathPtr p(plutovg_path_create());
				canvasImpl::toPlutovg(_path, p.get());
				plutovg_canvas_clip_path(m_canvas, p.get());
				reduceClipBounds(canvasImpl::pathBounds(_path));
			}

			void reduceClipRegion(const CanvasRectI& _r) override
			{
				if (!m_canvas)
					return;
				plutovg_canvas_clip_rect(m_canvas, static_cast<float>(_r.x), static_cast<float>(_r.y), static_cast<float>(_r.width), static_cast<float>(_r.height));
				reduceClipBounds(_r);
			}

			CanvasRectI getClipBounds() const override
			{
				// in the coordinates of the current translation
				const auto x0 = static_cast<int>(std::floor(static_cast<float>(m_state.clip.x) - m_state.tx));
				const auto y0 = static_cast<int>(std::floor(static_cast<float>(m_state.clip.y) - m_state.ty));
				const auto x1 = static_cast<int>(std::ceil(static_cast<float>(m_state.clip.x + m_state.clip.width) - m_state.tx));
				const auto y1 = static_cast<int>(std::ceil(static_cast<float>(m_state.clip.y + m_state.clip.height) - m_state.ty));
				return { x0, y0, x1 - x0, y1 - y0 };
			}

			void addTranslation(const float _x, const float _y) override
			{
				m_state.tx += _x;
				m_state.ty += _y;
				if (m_canvas)
					plutovg_canvas_translate(m_canvas, _x, _y);
			}

			CanvasPath createStrokedPath(const CanvasPath& _path, const CanvasStroke& _stroke) const override
			{
				return canvasImpl::strokeOutline(_path, _stroke);
			}

			CanvasRectI getPathBounds(const CanvasPath& _path) const override
			{
				return canvasImpl::pathBounds(_path);
			}

			std::vector<uint32_t> createGradientLookupTable(const CanvasLinearGradient& _gradient, const int _count) const override
			{
				return canvasImpl::lookupTable(_gradient, _count);
			}

		private:
			struct Fill
			{
				enum class Kind { Colour, Linear, Image };

				Kind kind = Kind::Colour;
				uint32_t argb = 0xff000000;		// a new context fills in opaque black
				CanvasLinearGradient linear;
				SurfacePtr image;
				float offsetX = 0.0f;
				float offsetY = 0.0f;
			};

			struct State
			{
				Fill fill;
				CanvasRectI clip;			// device pixels
				float tx = 0.0f, ty = 0.0f;	// translation
			};

			// The device pixels a fill of the user-space rectangle can touch, within the clip.
			CanvasRectI userArea(const float _x0, const float _y0, const float _x1, const float _y1) const
			{
				const auto x0 = static_cast<int>(std::floor(_x0 + m_state.tx)) - 1;
				const auto y0 = static_cast<int>(std::floor(_y0 + m_state.ty)) - 1;
				const auto x1 = static_cast<int>(std::ceil(_x1 + m_state.tx)) + 1;
				const auto y1 = static_cast<int>(std::ceil(_y1 + m_state.ty)) + 1;
				return intersect(m_state.clip, { x0, y0, x1 - x0, y1 - y0 });
			}

			// A linear gradient as an image over the device area: each pixel takes the
			// colour at its position along the gradient line from the lookup table. The
			// table interpolates the stops' unpremultiplied colours, as the original build's
			// gradients do (measured against its renders; interpolating premultiplied
			// colours reads about 11 levels off on translucent stops).
			bool linearGradientImage(const CanvasLinearGradient& _g, const CanvasRectI& _area)
			{
				constexpr int lutSize = 1024;
				const auto lut = canvasImpl::lookupTable(_g, lutSize);
				const float gx = _g.x2 - _g.x1, gy = _g.y2 - _g.y1;
				const float len2 = gx * gx + gy * gy;
				auto* s = plutovg_surface_create(_area.width, _area.height);
				if (!s)
					return false;
				auto* data = plutovg_surface_get_data(s);
				const auto stride = plutovg_surface_get_stride(s);
				for (int y = 0; y < _area.height; ++y)
				{
					auto* row = reinterpret_cast<uint32_t*>(data + static_cast<size_t>(y) * stride);
					const float py = static_cast<float>(_area.y + y) + 0.5f - m_state.ty - _g.y1;
					for (int x = 0; x < _area.width; ++x)
					{
						const float px = static_cast<float>(_area.x + x) + 0.5f - m_state.tx - _g.x1;
						const float t = std::clamp((px * gx + py * gy) / len2, 0.0f, 1.0f);
						row[x] = swapRedBlue(lut[static_cast<size_t>(std::nearbyint(t * (lutSize - 1)))]);
					}
				}
				m_state.fill.image = SurfacePtr(s, SurfaceDeleter());
				plutovg_matrix_t offset;
				plutovg_matrix_init_translate(&offset, static_cast<float>(_area.x) - m_state.tx, static_cast<float>(_area.y) - m_state.ty);
				plutovg_canvas_set_texture(m_canvas, s, PLUTOVG_TEXTURE_TYPE_PLAIN, 1.0f, &offset);
				return true;
			}

			// Makes the current fill plutovg's paint for a fill of the device area. False if
			// it paints nothing.
			bool applyFill(const CanvasRectI& _area)
			{
				if (_area.isEmpty())
					return false;
				const auto& f = m_state.fill;
				switch (f.kind)
				{
				case Fill::Kind::Colour:
					{
						const auto c = swappedColour(f.argb);
						plutovg_canvas_set_rgba(m_canvas, c.r, c.g, c.b, c.a);
						return true;
					}
				case Fill::Kind::Linear:
					{
						const auto stops = canvasImpl::orderedStops(f.linear);
						if (stops.empty())
							return false;
						if (f.linear.x1 != f.linear.x2 || f.linear.y1 != f.linear.y2)
							return linearGradientImage(f.linear, _area);
						std::vector<plutovg_gradient_stop_t> pv;
						pv.reserve(stops.size());
						for (const auto& [offset, argb] : stops)
							pv.push_back({ offset, swappedColour(argb) });
						plutovg_canvas_set_linear_gradient(m_canvas, f.linear.x1, f.linear.y1, f.linear.x2, f.linear.y2,
							PLUTOVG_SPREAD_METHOD_PAD, pv.data(), static_cast<int>(pv.size()), nullptr);
						return true;
					}
				case Fill::Kind::Image:
					{
						if (!f.image)
							return false;
						plutovg_matrix_t offset;
						plutovg_matrix_init_translate(&offset, f.offsetX, f.offsetY);
						plutovg_canvas_set_texture(m_canvas, f.image.get(), PLUTOVG_TEXTURE_TYPE_PLAIN, 1.0f, &offset);
						return true;
					}
				}
				return false;
			}

			// intersects the clip bounds with a rectangle in the current coordinates
			void reduceClipBounds(const CanvasRectI& _r)
			{
				const auto x0 = static_cast<int>(std::floor(static_cast<float>(_r.x) + m_state.tx));
				const auto y0 = static_cast<int>(std::floor(static_cast<float>(_r.y) + m_state.ty));
				const auto x1 = static_cast<int>(std::ceil(static_cast<float>(_r.x + _r.width) + m_state.tx));
				const auto y1 = static_cast<int>(std::ceil(static_cast<float>(_r.y + _r.height) + m_state.ty));
				m_state.clip = intersect(m_state.clip, { x0, y0, x1 - x0, y1 - y0 });
			}

			CanvasRaster& m_raster;
			plutovg_surface_t* m_surface = nullptr;
			plutovg_canvas_t* m_canvas = nullptr;
			State m_state;
			std::vector<State> m_stack;
		};
	}

	std::unique_ptr<CanvasGraphics> createCanvasGraphics(CanvasRaster& _raster)
	{
		return std::make_unique<PulpCanvasGraphics>(_raster);
	}
}
