#pragma once

// The drawing surface of a canvas element in the Pulp build: premultiplied RGBA8,
// top-left origin. Upstream uses a framework image and graphics context; paths, fills,
// strokes and gradients are drawn into it by canvas::Painter (canvas/canvasPainter.h).

#include <algorithm>
#include <cstdint>
#include <vector>

namespace juceRmlUi
{
	class CanvasRaster
	{
	public:
		CanvasRaster(const int _width, const int _height) : m_width(_width), m_height(_height), m_pixels(static_cast<size_t>(_width) * _height * 4, 0)
		{
		}

		int width() const { return m_width; }
		int height() const { return m_height; }

		uint8_t* data() { return m_pixels.data(); }
		const std::vector<uint8_t>& pixels() const { return m_pixels; }

		void clear() { std::fill(m_pixels.begin(), m_pixels.end(), 0); }

		// Fills the whole surface with one premultiplied colour.
		void fill(const uint8_t _r, const uint8_t _g, const uint8_t _b, const uint8_t _a)
		{
			for (size_t i = 0; i + 3 < m_pixels.size(); i += 4)
			{
				m_pixels[i] = _r;
				m_pixels[i + 1] = _g;
				m_pixels[i + 2] = _b;
				m_pixels[i + 3] = _a;
			}
		}

	private:
		int m_width;
		int m_height;
		std::vector<uint8_t> m_pixels;
	};
}
