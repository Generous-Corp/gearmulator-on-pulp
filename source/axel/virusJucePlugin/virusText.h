#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace virus
{
	// The name a ROM file is shown with: the last element of its path, trailing separators ignored, without the
	// extension (from the last dot on, unless that dot starts the name). ROM paths are absolute; the separator is
	// the platform's, plus '/' on Windows
	inline std::string romDisplayName(const std::string& _filename)
	{
#ifdef _WIN32
		constexpr const char* separators = "\\/";
#else
		constexpr const char* separators = "/";
#endif
		auto path = _filename;
		while (path.size() > 1 && path.find_last_of(separators) == path.size() - 1)
			path.pop_back();
		const auto sep = path.find_last_of(separators);
		auto name = sep == std::string::npos ? path : path.substr(sep + 1);
		const auto dot = name.find_last_of('.');
		if (dot != std::string::npos && dot > 0)
			name.resize(dot);
		return name;
	}

	// A skin colour attribute, "RRGGBBAA" or "RRGGBB" (alpha 255), as 0xAARRGGBB; false for any other length.
	// A string of the right length that is not all hex digits leaves the unread components 0
	inline bool parseArgb(uint32_t& _argb, const std::string& _colorString)
	{
		unsigned int r = 0, g = 0, b = 0, a = 255;
		if (_colorString.size() == 8)
			std::sscanf(_colorString.c_str(), "%02x%02x%02x%02x", &r, &g, &b, &a);
		else if (_colorString.size() == 6)
			std::sscanf(_colorString.c_str(), "%02x%02x%02x", &r, &g, &b);
		else
			return false;
		_argb = (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(r)) << 16) |
			(static_cast<uint32_t>(static_cast<uint8_t>(g)) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(b));
		return true;
	}

	// The characters of a UTF-8 preset name as the name parameters store them: one per code point, each code
	// point's low eight bits, up to the first NUL. The names come from the RmlUi text editor, which gives valid
	// UTF-8; invalid UTF-8 is outside what this was measured on
	inline std::vector<uint8_t> presetNameChars(const std::string& _name)
	{
		std::vector<uint8_t> out;
		const auto* s = reinterpret_cast<const uint8_t*>(_name.data());
		const size_t n = _name.size();
		size_t i = 0;
		while (i < n)
		{
			const uint8_t c = s[i];
			if (c == 0)
				break;
			uint32_t cp;
			size_t len;
			if (c < 0x80)					{ cp = c; len = 1; }
			else if ((c & 0xe0) == 0xc0)	{ cp = c & 0x1f; len = 2; }
			else if ((c & 0xf0) == 0xe0)	{ cp = c & 0x0f; len = 3; }
			else if ((c & 0xf8) == 0xf0)	{ cp = c & 0x07; len = 4; }
			else							{ cp = c; len = 1; }
			for (size_t k = 1; k < len; ++k)
				cp = (cp << 6) | (i + k < n ? (s[i + k] & 0x3f) : 0);
			out.push_back(static_cast<uint8_t>(cp));
			i += len;
		}
		return out;
	}
}
