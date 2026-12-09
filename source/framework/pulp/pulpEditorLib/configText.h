#pragma once

// The text forms of typed settings, as the original build writes and reads them. Every rule is measured
// against that build; a table of the rows is the input of pulpConfigTest, which checks each of them.

#include <string>

namespace jucePluginEditorLib::configText
{
	// "1" / "0"
	std::string write(bool _value);
	// decimal
	std::string write(int _value);
	// 16 significant digits, trailing zeros dropped but at least one after the point ("100.0"). Fixed notation
	// for 1e-5 < |v| < 1e6, otherwise "<mantissa>e<exponent>" with no '+' and no leading zeros ("1.0e6",
	// "1.23456789e-7"). "inf", "-inf", "nan"; -0 is "-0.0".
	std::string write(double _value);

	// Leading whitespace, an optional sign, then decimal digits up to the first other character; no digits is 0.
	// Accumulates in 32 bits with wraparound ("9999999999" is 1410065407).
	int readInt(const std::string& _text);
	// readInt(_text) != 0: "true" is false, "0.5" is false, "2" is true.
	bool readBool(const std::string& _text);
	// A decimal number (no hexadecimal), rounded to nearest from its first 18 digits: counted from the first
	// non-zero digit of the integer part and from the first digit of the fraction, so leading zeros of a
	// fraction count ("0." followed by 18 zeros and a 1 is 0). "inf"/"infinity" in any case is infinite,
	// "nan" in any spelling is the default. A zero, or a subnormal result, is +0 without a decimal point
	// and keeps its sign with one ("-0" is 0, "-0.0" is -0). No digits at all is 0.
	double readDouble(const std::string& _text, double _default);
}
