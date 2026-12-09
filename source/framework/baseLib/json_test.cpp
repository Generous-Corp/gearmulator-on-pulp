// Settings files written by earlier releases must read back and rewrite
// byte-identically, so every case below pins the exact output bytes: two-space
// indentation, "\r\n" line breaks, lower-case \uXXXX escapes outside 32..126 with
// UTF-16 surrogate pairs above U+FFFF, and the empty-object layout.
//
// Run with --print to print this implementation's output, one "<name>\t<hex>"
// line per case.

#include "json.h"

#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

using baseLib::json::Value;

namespace
{
	Value obj() { return Value::makeObject(); }

	struct Case
	{
		const char* name;
		std::function<std::string()> run;
	};

	std::string parseCase(const char* _doc)
	{
		return baseLib::json::toString(baseLib::json::parse(_doc), false);
	}

	std::vector<Case> cases()
	{
		return {
			{"emptyObject", [] { return baseLib::json::toString(obj()); }},
			{"emptyArray", [] { return baseLib::json::toString(Value::makeArray()); }},
			{"nestedLayout", []
			{
				auto o = obj();
				o.setProperty("datasources", Value::makeArray());
				o.setProperty("tags", obj());
				auto inner = obj();
				inner.setProperty("a", 1);
				auto b = Value::makeArray();
				b.add("x");
				b.add("y");
				inner.setProperty("b", b);
				o.setProperty("nested", inner);
				return baseLib::json::toString(o);
			}},
			{"scalars", []
			{
				auto o = obj();
				o.setProperty("zero", 0);
				o.setProperty("minusOne", -1);
				o.setProperty("int32max", 2147483647);
				o.setProperty("argb", static_cast<int64_t>(0xffff0000u));
				o.setProperty("big", static_cast<int64_t>(-5000000000LL));
				o.setProperty("t", true);
				o.setProperty("f", false);
				o.setProperty("n", Value());
				return baseLib::json::toString(o);
			}},
			{"strings", []
			{
				auto o = obj();
				o.setProperty("escapes", "q\" b\\ s/ \a\b\f\t\r\n end");
				o.setProperty("control", "\x01\x1f\x7f");
				o.setProperty("latin", "\xc3\xbc");
				o.setProperty("euro", "\xe2\x82\xac");
				o.setProperty("emoji", "\xf0\x9f\x98\x80");
				o.setProperty("key \"with\" quote\xc3\xbc", 1);
				return baseLib::json::toString(o);
			}},
			{"replaceKeepsOrder", []
			{
				auto o = obj();
				o.setProperty("a", 1);
				o.setProperty("b", 2);
				o.setProperty("a", 3);
				return baseLib::json::toString(o);
			}},
			{"mixedArray", []
			{
				auto a = Value::makeArray();
				a.add(1);
				a.add("s");
				a.add(Value::makeArray());
				a.add(obj());
				auto inner = Value::makeArray();
				inner.add(2);
				inner.add(3);
				a.add(inner);
				return baseLib::json::toString(a);
			}},
			{"parseDb", [] { return parseCase("{\"datasources\":[{\"type\":\"folder\",\"name\":\"/music/x/presets\"}],\"midiBankAssignments\":[{\"type\":\"file\",\"name\":\"/a.syx\",\"bank\":-1,\"midiBankNumber\":3}],\"tags\":{\"category\":[\"Bass\",\"Lead\"]},\"tagColors\":{\"category\":{\"Bass\":4294901760}},\"patches\":{}}"); }},
			{"parseEscapes", [] { return parseCase("{\"s\": \"\\u00fc \\u20ac \\ud83d\\ude00 \\/ \\' \\a\", 'single': 'q', \"n\": -12, \"d\": 1.5, \"e\": 2e3}"); }},
			{"parseEscapeValues", [] { return parseCase("{\"s\": \"\\u00fc \\u20ac \\ud83d\\ude00 \\/ \\' \\a\", \"n\": -12, \"d\": 1.5, \"e\": 2e3, \"q\": 'single'}"); }},
			{"parseDuplicate", [] { return parseCase("{\"a\": 1, \"b\": 2, \"a\": 3}"); }},
			{"parseWhitespace", [] { return parseCase(" \r\n\t{ \"a\" : [ 1 , 2 ] , \"b\" : { } } "); }},
			{"parseInvalid", [] { return parseCase("{\"a\": }"); }},
			{"parseTopLevelArray", [] { return parseCase("[1, \"x\", {\"k\": []}]"); }},
			{"parseUtf8", [] { return parseCase("{\"name\": \"Renamed \xc3\xbc\xe2\x82\xac\"}"); }},
			// skins in the tree carry one trailing comma before a closing bracket
			{"parseTrailingComma", [] { return parseCase("{\"a\": [1, 2, ], \"b\": {\"c\": 1, }, }"); }},
			{"parseDoubleDigits", [] { return parseCase("[0.7156627073906485, 0.1, 1e14, 1e15, -0.0, 5e-324, 1e-7, 1., 2.5e-8, 1.7976931348623157e308]"); }},
			{"toBoolTable", []
			{
				// the strings a MIDI learn preset's "invert" field is read from
				std::string r;
				for (const char* t : {"no", "No", "NO", "false", "False", "FALSE", "true", "TRUE", "True", "YES", "Yes", " yes", "yes ", " true", "0", "00", "1", "-1", "2", "0.0", "0.5", "1.5", "1e3", "x", "y", "t", "on", "off", "", "  ", "0x1", "+1", "-0", "yes"})
					r += baseLib::json::Value(std::string(t)).toBool() ? '1' : '0';
				r += baseLib::json::Value(0.5).toBool() ? '1' : '0';
				r += baseLib::json::Value(-0.0).toBool() ? '1' : '0';
				r += baseLib::json::Value().toBool() ? '1' : '0';
				r += baseLib::json::Value::makeArray().toBool() ? '1' : '0';
				r += baseLib::json::Value::makeObject().toBool() ? '1' : '0';
				return r;
			}},
		};
	}

	std::string toHex(const std::string& _s)
	{
		std::string r;
		char buf[3];
		for (const auto c : _s)
		{
			snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned char>(c));
			r += buf;
		}
		return r;
	}

	// expected output bytes, one hex string per case
	const std::map<std::string, std::string>& goldens()
	{
		static const std::map<std::string, std::string> g = {
			{"emptyObject", "7b0d0a7d"},
			{"emptyArray", "5b5d"},
			{"nestedLayout", "7b0d0a20202264617461736f7572636573223a205b5d2c0d0a20202274616773223a207b0d0a20207d2c0d0a2020226e6573746564223a207b0d0a202020202261223a20312c0d0a202020202262223a205b0d0a2020202020202278222c0d0a2020202020202279220d0a202020205d0d0a20207d0d0a7d"},
			{"scalars", "7b0d0a2020227a65726f223a20302c0d0a2020226d696e75734f6e65223a202d312c0d0a202022696e7433326d6178223a20323134373438333634372c0d0a20202261726762223a20343239343930313736302c0d0a202022626967223a202d353030303030303030302c0d0a20202274223a20747275652c0d0a20202266223a2066616c73652c0d0a2020226e223a206e756c6c0d0a7d"},
			{"strings", "7b0d0a20202265736361706573223a2022715c2220625c5c20732f205c615c625c665c745c725c6e20656e64222c0d0a202022636f6e74726f6c223a20225c75303030315c75303031665c7530303766222c0d0a2020226c6174696e223a20225c7530306663222c0d0a2020226575726f223a20225c7532306163222c0d0a202022656d6f6a69223a20225c75643833645c7564653030222c0d0a2020226b6579205c22776974685c222071756f74655c7530306663223a20310d0a7d"},
			{"replaceKeepsOrder", "7b0d0a20202261223a20332c0d0a20202262223a20320d0a7d"},
			{"mixedArray", "5b0d0a2020312c0d0a20202273222c0d0a20205b5d2c0d0a20207b0d0a20207d2c0d0a20205b0d0a20202020322c0d0a20202020330d0a20205d0d0a5d"},
			{"parseDb", "7b0d0a20202264617461736f7572636573223a205b0d0a202020207b0d0a2020202020202274797065223a2022666f6c646572222c0d0a202020202020226e616d65223a20222f6d757369632f782f70726573657473220d0a202020207d0d0a20205d2c0d0a2020226d69646942616e6b41737369676e6d656e7473223a205b0d0a202020207b0d0a2020202020202274797065223a202266696c65222c0d0a202020202020226e616d65223a20222f612e737978222c0d0a2020202020202262616e6b223a202d312c0d0a202020202020226d69646942616e6b4e756d626572223a20330d0a202020207d0d0a20205d2c0d0a20202274616773223a207b0d0a202020202263617465676f7279223a205b0d0a2020202020202242617373222c0d0a202020202020224c656164220d0a202020205d0d0a20207d2c0d0a202022746167436f6c6f7273223a207b0d0a202020202263617465676f7279223a207b0d0a2020202020202242617373223a20343239343930313736300d0a202020207d0d0a20207d2c0d0a20202270617463686573223a207b0d0a20207d0d0a7d"},
			{"parseEscapes", "6e756c6c"},
			{"parseEscapeValues", "7b0d0a20202273223a20225c7530306663205c7532306163205c75643833645c7564653030202f2027205c61222c0d0a2020226e223a202d31322c0d0a20202264223a20312e352c0d0a20202265223a20323030302e302c0d0a20202271223a202273696e676c65220d0a7d"},
			{"parseDuplicate", "7b0d0a20202261223a20332c0d0a20202262223a20320d0a7d"},
			{"parseWhitespace", "7b0d0a20202261223a205b0d0a20202020312c0d0a20202020320d0a20205d2c0d0a20202262223a207b0d0a20207d0d0a7d"},
			{"parseInvalid", "6e756c6c"},
			{"parseTopLevelArray", "5b0d0a2020312c0d0a20202278222c0d0a20207b0d0a20202020226b223a205b5d0d0a20207d0d0a5d"},
			{"parseUtf8", "7b0d0a2020226e616d65223a202252656e616d6564205c75303066635c7532306163220d0a7d"},
			// generated by the earlier baseLib build, the format these files were written in, except that magnitudes from 1e300 up keep 17 digits so they read back
			{"parseTrailingComma", "7b0d0a20202261223a205b0d0a20202020312c0d0a20202020320d0a20205d2c0d0a20202262223a207b0d0a202020202263223a20310d0a20207d0d0a7d"},
			{"parseDoubleDigits", "5b0d0a2020302e3731353636323730373339303634392c0d0a2020302e312c0d0a20203130303030303030303030303030302e302c0d0a202031652b31352c0d0a20202d302e302c0d0a2020342e3934303635363435383431323437652d3332342c0d0a202031652d30372c0d0a2020312e302c0d0a2020322e35652d30382c0d0a2020312e37393736393331333438363233313537652b3330380d0a5d"},
			// how MidiLearnMapping::fromJson reads the invert field from these strings
			{"toBoolTable", "303030303030313131313131313130303131313030313130303030303030303130313130303131"},
		};
		return g;
	}
}

int main(const int _argc, char** _argv)
{
	const bool print = _argc > 1 && std::strcmp(_argv[1], "--print") == 0;

	int failures = 0;

	for (const auto& c : cases())
	{
		const auto out = toHex(c.run());

		if(print)
		{
			printf("%s\t%s\n", c.name, out.c_str());
			continue;
		}

		const auto it = goldens().find(c.name);
		if(it == goldens().end())
		{
			printf("FAIL %s: no golden\n", c.name);
			++failures;
		}
		else if(it->second != out)
		{
			printf("FAIL %s:\n  expected %s\n  actual   %s\n", c.name, it->second.c_str(), out.c_str());
			++failures;
		}
	}

	if(!print)
		printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);

	return failures ? 1 : 0;
}
