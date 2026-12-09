#pragma once

// The clipboard text of the product: what the original writes for "Copy Patch", "Copy current Patch" and
// "Copy region", and how it reads it back (pluginLib::Clipboard::createJsonString / getDataFromString).
//
// Written: a JSON object in the layout the framework's JSON type's toString gives it, CRLF line ends and two-space
// indentation: plugin, pluginVersion, pluginVersionNumber (as text), formatVersion 1, then region and
// parameters (integers, in the order given) when there are parameters, then sysex (lowercase hex pairs on
// one line) when there is a dump. Measured on the installed original's own clipboard.
//
// Read: a copy of this product (its name, version 10315 or later, format 1) gives its region, parameters
// and sysex; anything else, including text that is no JSON at all, gives the dump in hex the text holds
// from its first F0 to its last F7. Numbers convert as the framework's var type converts them (a version number is
// written as text; "77" is 77).
//
// Header only and free of the patch database, so the product's region menus share it.

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "choc/text/choc_JSON.h"

namespace pulpPatchManagerUi
{
	struct ClipboardContent
	{
		std::string plugin;
		std::string region;
		std::vector<std::pair<std::string, int>> parameters;	// in the text's order
		std::vector<uint8_t> sysex;

		bool empty() const { return sysex.empty() && parameters.empty(); }
	};

	// the bytes from the first "f0" to the last "f7" of a hex text, blanks ignored, any case; empty if there is
	// none or the digits are odd in number (as the original: a pair that is no hex reads as what strtoul makes of it)
	inline std::vector<uint8_t> sysexFromHexText(std::string_view _text)
	{
		std::string text;
		text.reserve(_text.size());
		for (const char c : _text)
		{
			if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
				continue;
			text += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}

		const auto first = text.find("f0");
		const auto last = text.rfind("f7");
		if (first == std::string::npos || last == std::string::npos || last <= first)
			return {};

		const auto hex = text.substr(first, last + 2 - first);
		if (hex.size() & 1)
			return {};

		std::vector<uint8_t> data;
		data.reserve(hex.size() / 2);
		for (size_t i = 0; i < hex.size(); i += 2)
		{
			const char pair[3] = {hex[i], hex[i + 1], 0};
			data.push_back(static_cast<uint8_t>(std::strtoul(pair, nullptr, 16)));
		}
		return data;
	}

	// lowercase hex pairs, one space apart, on one line
	inline std::string sysexToHexText(const std::vector<uint8_t>& _sysex)
	{
		static constexpr char g_digits[] = "0123456789abcdef";
		std::string hex;
		hex.reserve(_sysex.size() * 3);
		for (size_t i = 0; i < _sysex.size(); ++i)
		{
			if (i)
				hex += ' ';
			hex += g_digits[_sysex[i] >> 4];
			hex += g_digits[_sysex[i] & 15];
		}
		return hex;
	}

	namespace clipboardDetail
	{
		// a JSON string as the framework's JSON type writes it
		inline std::string jsonString(std::string_view _s)
		{
			std::string out = "\"";
			for (const char c : _s)
			{
				switch (c)
				{
				case '"':	out += "\\\""; break;
				case '\\':	out += "\\\\"; break;
				case '\n':	out += "\\n"; break;
				case '\r':	out += "\\r"; break;
				case '\t':	out += "\\t"; break;
				default:
					if (static_cast<unsigned char>(c) < 0x20)
					{
						char buf[8];
						std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
						out += buf;
					}
					else
					{
						out += c;
					}
				}
			}
			return out + "\"";
		}

		// The framework's var type's integer conversion: a number as it is, a string by its leading integer
		inline int toInt(const choc::value::ValueView& _v)
		{
			if (_v.isInt())
				return static_cast<int>(_v.get<int64_t>());
			if (_v.isFloat())
				return static_cast<int>(_v.get<double>());
			if (_v.isBool())
				return _v.getBool() ? 1 : 0;
			if (_v.isString())
				return std::atoi(std::string(_v.getString()).c_str());
			return 0;
		}

		inline std::string toText(const choc::value::ValueView& _v)
		{
			if (_v.isString())
				return std::string(_v.getString());
			if (_v.isInt())
				return std::to_string(_v.get<int64_t>());
			return {};
		}
	}

	inline std::string clipboardText(std::string_view _productName, std::string_view _version, const uint32_t _versionNumber,
		std::string_view _region, const std::vector<std::pair<std::string, int>>& _parameters, const std::vector<uint8_t>& _sysex)
	{
		if (_parameters.empty() && _sysex.empty())
			return {};

		using clipboardDetail::jsonString;
		constexpr const char* nl = "\r\n";

		std::string text = "{";
		text += nl; text += "  \"plugin\": " + jsonString(_productName) + ",";
		text += nl; text += "  \"pluginVersion\": " + jsonString(_version) + ",";
		text += nl; text += "  \"pluginVersionNumber\": " + jsonString(std::to_string(_versionNumber)) + ",";
		text += nl; text += "  \"formatVersion\": 1";
		if (!_region.empty())
		{
			text += ","; text += nl; text += "  \"region\": " + jsonString(_region);
		}
		if (!_parameters.empty())
		{
			text += ","; text += nl; text += "  \"parameters\": {";
			for (size_t i = 0; i < _parameters.size(); ++i)
			{
				text += i ? "," : "";
				text += nl; text += "    " + jsonString(_parameters[i].first) + ": " + std::to_string(_parameters[i].second);
			}
			text += nl; text += "  }";
		}
		if (!_sysex.empty())
		{
			text += ","; text += nl; text += "  \"sysex\": " + jsonString(sysexToHexText(_sysex));
		}
		text += nl; text += "}";
		return text;
	}

	// _known: whether the product has a parameter of that name; others are skipped, as the original does
	inline ClipboardContent parseClipboardText(std::string_view _productName, std::string_view _text,
		const std::function<bool(const std::string&)>& _known = {}, const uint32_t _minimumVersionNumber = 10315)
	{
		ClipboardContent data;
		if (_text.empty())
			return data;

		const auto raw = [&]
		{
			data = {};
			data.sysex = sysexFromHexText(_text);
			return data;
		};

		choc::value::Value json;
		try
		{
			json = choc::json::parse(_text);
		}
		catch (const std::exception&)
		{
			return raw();
		}
		if (!json.isObject())
			return raw();

		const auto member = [&](const char* _key) -> choc::value::ValueView
		{
			return json.hasObjectMember(_key) ? json[_key] : choc::value::ValueView{};
		};

		data.plugin = clipboardDetail::toText(member("plugin"));
		if (data.plugin != _productName)
			return raw();
		if (clipboardDetail::toInt(member("pluginVersionNumber")) < static_cast<int>(_minimumVersionNumber))
			return raw();
		if (clipboardDetail::toInt(member("formatVersion")) != 1)
			return raw();

		data.region = clipboardDetail::toText(member("region"));

		const auto params = member("parameters");
		if (params.isObject())
		{
			for (uint32_t i = 0; i < params.size(); ++i)
			{
				const auto m = params.getObjectMemberAt(i);
				const std::string name(m.name);
				const int value = clipboardDetail::toInt(m.value);
				for (const auto& p : data.parameters)
				{
					if (p.first == name)
						return raw();	// a parameter twice: something is very wrong
				}
				if (value < 0 || value > 127)
					return raw();
				if (_known && !_known(name))
					continue;	// a parameter of another version, ignored
				data.parameters.emplace_back(name, value);
			}
		}

		const auto sysex = clipboardDetail::toText(member("sysex"));
		if (!sysex.empty())
			data.sysex = sysexFromHexText(sysex);
		return data;
	}
}
