// Pulp counterparts of the colour, rounding and text helpers rmlCanvasGraphicsJuce.cpp
// implements with framework. Standard definitions; each is to be pinned against the framework
// build's values by a measured table.

#include "juceRmlUi/rmlCanvasGraphics.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace juceRmlUi
{
	namespace canvasMath
	{
		int roundToInt(const double _value)
		{
			return static_cast<int>(std::lround(_value));
		}
	}

	namespace
	{
		uint8_t channel(const float _v)
		{
			return static_cast<uint8_t>(std::clamp(canvasMath::roundToInt(_v * 255.0f), 0, 255));
		}
	}

	namespace canvasColour
	{
		uint32_t fromHSV(float _hue, const float _saturation, const float _brightness, const float _alpha)
		{
			_hue -= std::floor(_hue);
			const float s = std::clamp(_saturation, 0.0f, 1.0f);
			const float v = std::clamp(_brightness, 0.0f, 1.0f);
			const float h = _hue * 6.0f;
			const int i = static_cast<int>(h) % 6;
			const float f = h - std::floor(h);
			const float p = v * (1.0f - s);
			const float q = v * (1.0f - s * f);
			const float t = v * (1.0f - s * (1.0f - f));
			float r = v, g = t, b = p;
			switch (i)
			{
			case 1: r = q; g = v; b = p; break;
			case 2: r = p; g = v; b = t; break;
			case 3: r = p; g = q; b = v; break;
			case 4: r = t; g = p; b = v; break;
			case 5: r = v; g = p; b = q; break;
			default: break;
			}
			return static_cast<uint32_t>(channel(_alpha)) << 24 | static_cast<uint32_t>(channel(r)) << 16 | static_cast<uint32_t>(channel(g)) << 8 | channel(b);
		}

		void getHSB(const uint32_t _argb, float& _hue, float& _saturation, float& _brightness)
		{
			const int r = (_argb >> 16) & 0xff, g = (_argb >> 8) & 0xff, b = _argb & 0xff;
			const int hi = std::max({r, g, b});
			const int lo = std::min({r, g, b});
			_brightness = static_cast<float>(hi) / 255.0f;
			_saturation = hi > 0 ? static_cast<float>(hi - lo) / static_cast<float>(hi) : 0.0f;
			if (hi == lo)
			{
				_hue = 0.0f;
				return;
			}
			const float d = static_cast<float>(hi - lo);
			float h;
			if (hi == r)
				h = static_cast<float>(g - b) / d;
			else if (hi == g)
				h = 2.0f + static_cast<float>(b - r) / d;
			else
				h = 4.0f + static_cast<float>(r - g) / d;
			h /= 6.0f;
			if (h < 0.0f)
				h += 1.0f;
			_hue = h;
		}

		uint32_t withHue(const uint32_t _argb, const float _hue)
		{
			float h, s, b;
			getHSB(_argb, h, s, b);
			return (fromHSV(_hue, s, b, 1.0f) & 0x00ffffff) | (_argb & 0xff000000);
		}

		uint32_t darker(const uint32_t _argb, const float _amount)
		{
			const float f = 1.0f / (1.0f + _amount);
			auto scale = [f](const uint32_t _c) { return static_cast<uint32_t>(static_cast<float>(_c) * f); };
			return (_argb & 0xff000000) | scale((_argb >> 16) & 0xff) << 16 | scale((_argb >> 8) & 0xff) << 8 | scale(_argb & 0xff);
		}

		std::string toDisplayString(const uint32_t _argb, const bool _includeAlpha)
		{
			char buf[9];
			if (_includeAlpha)
				std::snprintf(buf, sizeof(buf), "%08X", _argb);
			else
				std::snprintf(buf, sizeof(buf), "%06X", _argb & 0xffffff);
			return buf;
		}
	}

	namespace canvasText
	{
		uint64_t hexValue(const std::string& _text)
		{
			uint64_t v = 0;
			for (const char c : _text)
			{
				const int d = std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
					: (c >= 'a' && c <= 'f') ? c - 'a' + 10
					: (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
				if (d >= 0)
					v = (v << 4) | static_cast<uint64_t>(d);
			}
			return v;
		}

		int intValue(const std::string& _text)
		{
			return static_cast<int>(std::strtol(_text.c_str(), nullptr, 10));
		}

		float floatValue(const std::string& _text)
		{
			return std::strtof(_text.c_str(), nullptr);
		}
	}
}
