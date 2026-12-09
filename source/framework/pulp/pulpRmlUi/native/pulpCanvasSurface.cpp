// Pulp counterpart of juceRmlUi/rmlElemCanvasJuce.cpp: the canvas element's drawing
// surface, a CanvasRaster with a CanvasGraphics on it.

#include "juceRmlUi/rmlElemCanvas.h"
#include "juceRmlUi/rmlCanvasGraphics.h"

#include "pulpCanvasRaster.h"
#include "pulpCanvasGraphicsFactory.h"

#include <algorithm>
#include <cstring>

namespace juceRmlUi
{
	struct ElemCanvas::Surface
	{
		Surface(const int _width, const int _height) : raster(_width, _height), graphics(createCanvasGraphics(raster))
		{
		}

		CanvasRaster raster;
		std::unique_ptr<CanvasGraphics> graphics;
	};

	void ElemCanvas::SurfaceDeleter::operator()(Surface* _surface) const
	{
		delete _surface;
	}

	ElemCanvas::~ElemCanvas() = default;

	void ElemCanvas::updateSurface()
	{
		if (!m_surface || m_surface->raster.width() != m_textureSize.x || m_surface->raster.height() != m_textureSize.y)
			m_surface.reset(new Surface(m_textureSize.x, m_textureSize.y));

		if (m_clearEveryFrame)
			m_surface->graphics->clear();

		m_repaintGraphicsCallback(*m_surface->graphics);
	}

	void ElemCanvas::surfaceToBuffer(std::vector<uint8_t>& _buffer)
	{
		// premultiplied RGBA, as the original build's conversion produces
		const auto& pixels = m_surface->raster.pixels();
		_buffer.resize(pixels.size());
		std::memcpy(_buffer.data(), pixels.data(), pixels.size());
	}

	void ElemCanvas::paintPlaceholder(CanvasGraphics& _graphics)
	{
		// upstream's placeholder gradient; the hint text it adds is left out (no text here)
		CanvasLinearGradient gradient;
		gradient.x2 = static_cast<float>(_graphics.getWidth());
		gradient.y2 = static_cast<float>(_graphics.getHeight());
		gradient.stops = {{0.0f, 0xffff0000}, {1.0f, 0xff0000ff}};
		_graphics.setLinearGradient(gradient);
		_graphics.fillAll();
	}
}
