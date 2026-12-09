#include "configText.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace jucePluginEditorLib::configText
{
	namespace
	{
		// by the bits: the build compiles with -Ofast, under which std::isnan and std::isinf fold to false
		uint64_t bitsOf(const double _v)
		{
			uint64_t b;
			std::memcpy(&b, &_v, sizeof(b));
			return b;
		}
		constexpr uint64_t g_expMask = 0x7ff0000000000000ull;
		constexpr uint64_t g_fracMask = 0x000fffffffffffffull;
		bool isNan(const double _v) { const auto b = bitsOf(_v); return (b & g_expMask) == g_expMask && (b & g_fracMask) != 0; }
		bool isInf(const double _v) { const auto b = bitsOf(_v); return (b & g_expMask) == g_expMask && (b & g_fracMask) == 0; }
		bool isZeroOrSubnormal(const double _v) { return (bitsOf(_v) & g_expMask) == 0; }
		bool isNegative(const double _v) { return (bitsOf(_v) >> 63) != 0; }
		double negativeZero() { const uint64_t b = 1ull << 63; double v; std::memcpy(&v, &b, sizeof(v)); return v; }
	}

	std::string write(const bool _value)
	{
		return _value ? "1" : "0";
	}

	std::string write(const int _value)
	{
		return std::to_string(_value);
	}

	std::string write(const double _value)
	{
		if (isNan(_value))
			return "nan";
		if (isInf(_value))
			return isNegative(_value) ? "-inf" : "inf";
		if (_value == 0.0)
			return isNegative(_value) ? "-0.0" : "0.0";

		// 16 significant digits: d.ddddddddddddddde[+-]xx
		char buf[64];
		std::snprintf(buf, sizeof(buf), "%.15e", _value);
		std::string s(buf);

		const auto ePos = s.find('e');
		if (ePos == std::string::npos)
			return s;
		const int exponent = std::atoi(s.c_str() + ePos + 1);
		const bool negative = s[0] == '-';
		std::string digits;
		for (size_t i = negative ? 1 : 0; i < ePos; ++i)
			if (s[i] != '.')
				digits += s[i];
		while (digits.size() > 1 && digits.back() == '0')
			digits.pop_back();

		const double a = std::fabs(_value);
		std::string out = negative ? "-" : "";

		if (a > 1e-5 && a < 1e6)
		{
			if (exponent >= 0)
			{
				const auto intLen = static_cast<size_t>(exponent) + 1;
				std::string intPart = digits.substr(0, std::min(intLen, digits.size()));
				while (intPart.size() < intLen)
					intPart += '0';
				const std::string frac = digits.size() > intLen ? digits.substr(intLen) : "0";
				out += intPart + "." + frac;
			}
			else
			{
				out += "0." + std::string(static_cast<size_t>(-exponent - 1), '0') + digits;
			}
		}
		else
		{
			out += digits.substr(0, 1) + "." + (digits.size() > 1 ? digits.substr(1) : "0") + "e" + std::to_string(exponent);
		}
		return out;
	}

	int readInt(const std::string& _text)
	{
		size_t i = 0;
		while (i < _text.size() && std::isspace(static_cast<unsigned char>(_text[i])))
			++i;
		bool negative = false;
		if (i < _text.size() && (_text[i] == '-' || _text[i] == '+'))
		{
			negative = _text[i] == '-';
			++i;
		}
		uint32_t v = 0;
		while (i < _text.size() && _text[i] >= '0' && _text[i] <= '9')
		{
			v = v * 10u + static_cast<uint32_t>(_text[i] - '0');
			++i;
		}
		if (negative)
			v = 0u - v;
		return static_cast<int>(v);
	}

	bool readBool(const std::string& _text)
	{
		return readInt(_text) != 0;
	}

	double readDouble(const std::string& _text, const double _default)
	{
		size_t i = 0;
		while (i < _text.size() && std::isspace(static_cast<unsigned char>(_text[i])))
			++i;

		std::string t;
		if (i < _text.size() && (_text[i] == '-' || _text[i] == '+'))
			t += _text[i++];

		auto startsWithNoCase = [&](const char* _word)
		{
			for (size_t k = 0; _word[k]; ++k)
				if (i + k >= _text.size() || std::tolower(static_cast<unsigned char>(_text[i + k])) != _word[k])
					return false;
			return true;
		};
		if (startsWithNoCase("nan"))
			return _default;
		if (startsWithNoCase("inf"))
			return t == "-" ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();

		// the digits the original build reads: 18, counted from the first non-zero digit of the integer part and
		// from the first digit of the fraction; later integer digits count as zeros, later fraction digits are
		// dropped
		constexpr int maxDigits = 18;
		int count = 0;
		bool started = false;
		bool anyDigit = false;
		while (i < _text.size() && std::isdigit(static_cast<unsigned char>(_text[i])))
		{
			const char c = _text[i++];
			anyDigit = true;
			if (c != '0')
				started = true;
			if (started)
				++count;
			t += count <= maxDigits ? c : '0';
		}
		bool point = false;
		if (i < _text.size() && _text[i] == '.')
		{
			point = true;
			++i;
			std::string frac;
			while (i < _text.size() && std::isdigit(static_cast<unsigned char>(_text[i])))
			{
				anyDigit = true;
				if (++count <= maxDigits)
					frac += _text[i];
				++i;
			}
			if (!frac.empty())
				t += "." + frac;
		}
		if (!anyDigit)
			return 0.0;
		if (i + 1 < _text.size() && (_text[i] == 'e' || _text[i] == 'E'))
		{
			size_t j = i + 1;
			std::string e = "e";
			if (_text[j] == '-' || _text[j] == '+')
				e += _text[j++];
			if (j < _text.size() && std::isdigit(static_cast<unsigned char>(_text[j])))
			{
				while (j < _text.size() && std::isdigit(static_cast<unsigned char>(_text[j])))
					e += _text[j++];
				t += e;
			}
		}

		const double v = std::strtod(t.c_str(), nullptr);
		// a zero without a decimal point is +0; a zero with one, or a subnormal, keeps its sign
		if (isZeroOrSubnormal(v))
			return point && isNegative(v) ? negativeZero() : 0.0;
		return v;
	}
}
