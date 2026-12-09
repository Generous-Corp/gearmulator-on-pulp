// JSON values, a reader and a writer.
//
// The reader accepts RFC 8259 JSON with a few relaxations: string values may be
// wrapped in single quotes, and the escapes \' and \a are understood. Property
// names must be double-quoted. The writer produces the layout described in json.h.

#include "json.h"

#include <charconv>
#include <cerrno>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>

#if defined(_WIN32)
#include <locale.h>
#elif defined(__APPLE__)
#include <xlocale.h>
#else
#include <locale.h>
#endif

namespace baseLib::json
{
	namespace
	{
		const Value g_voidValue;

		bool isAsciiSpace(const char _c)
		{
			return _c == ' ' || _c == '\t' || _c == '\r' || _c == '\n' || _c == '\v' || _c == '\f';
		}

		bool isDigit(const char _c)
		{
			return _c >= '0' && _c <= '9';
		}

		char asciiLower(const char _c)
		{
			return (_c >= 'A' && _c <= 'Z') ? static_cast<char>(_c - 'A' + 'a') : _c;
		}

		// Reads an optional sign and the decimal digits that follow it, after any
		// leading white space. Anything after the digits is ignored. Saturates at the
		// int64 limits.
		int64_t leadingInteger(const std::string& _s)
		{
			size_t i = 0;
			while (i < _s.size() && isAsciiSpace(_s[i]))
				++i;

			bool negative = false;
			if (i < _s.size() && (_s[i] == '-' || _s[i] == '+'))
			{
				negative = _s[i] == '-';
				++i;
			}

			uint64_t magnitude = 0;
			const uint64_t limit = negative
				? static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1u
				: static_cast<uint64_t>(std::numeric_limits<int64_t>::max());

			for (; i < _s.size() && isDigit(_s[i]); ++i)
			{
				const auto digit = static_cast<uint64_t>(_s[i] - '0');
				if (magnitude > (limit - digit) / 10u)
				{
					magnitude = limit;
					break;
				}
				magnitude = magnitude * 10u + digit;
			}

			if (negative)
				return magnitude == limit ? std::numeric_limits<int64_t>::min() : -static_cast<int64_t>(magnitude);
			return static_cast<int64_t>(magnitude);
		}

		int clampToInt(const int64_t _v)
		{
			if (_v > std::numeric_limits<int>::max())
				return std::numeric_limits<int>::max();
			if (_v < std::numeric_limits<int>::min())
				return std::numeric_limits<int>::min();
			return static_cast<int>(_v);
		}

		// Doubles are parsed with strtod_l in the "C" locale, so a decimal point is always '.', whatever the
		// process locale. std::from_chars for double would also be locale-independent, but Apple's library
		// provides it only from macOS 26, newer than the products' deployment target. The locale is created
		// once (thread-safe static initialisation) and kept for the life of the process.
#if defined(_WIN32)
		using CLocale = _locale_t;
		CLocale cLocale()
		{
			static const CLocale loc = _create_locale(LC_ALL, "C");
			return loc;
		}
		double strtodC(const char* _s, char** _end) { return _strtod_l(_s, _end, cLocale()); }
#else
		using CLocale = locale_t;
		CLocale cLocale()
		{
			static const CLocale loc = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
			return loc;
		}
		double strtodC(const char* _s, char** _end) { return strtod_l(_s, _end, cLocale()); }
#endif

		bool matchWordCI(const char* _p, const char* _end, const char* _word)
		{
			const size_t n = std::strlen(_word);
			if (static_cast<size_t>(_end - _p) < n)
				return false;
			for (size_t i = 0; i < n; ++i)
				if (asciiLower(_p[i]) != _word[i])
					return false;
			return true;
		}

		// The length of the number at the start of [_b, _e) in the form std::from_chars(general) accepts:
		// an optional '-' (no '+', no leading space, no hex), then inf, infinity, nan or nan(chars), or decimal
		// digits with an optional fraction and an optional exponent. 0 when there is none.
		size_t numberPrefix(const char* _b, const char* _e)
		{
			const char* p = _b;
			if (p < _e && *p == '-')
				++p;
			if (matchWordCI(p, _e, "infinity"))
				return static_cast<size_t>(p + 8 - _b);
			if (matchWordCI(p, _e, "inf"))
				return static_cast<size_t>(p + 3 - _b);
			if (matchWordCI(p, _e, "nan"))
			{
				p += 3;
				if (p < _e && *p == '(')
				{
					const char* q = p + 1;
					while (q < _e && (isDigit(*q) || (*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '_'))
						++q;
					if (q < _e && *q == ')')
						p = q + 1;
				}
				return static_cast<size_t>(p - _b);
			}
			size_t digits = 0;
			while (p < _e && isDigit(*p)) { ++p; ++digits; }
			if (p < _e && *p == '.')
			{
				++p;
				while (p < _e && isDigit(*p)) { ++p; ++digits; }
			}
			if (digits == 0)
				return 0;
			if (p < _e && (*p == 'e' || *p == 'E'))
			{
				const char* q = p + 1;
				if (q < _e && (*q == '+' || *q == '-'))
					++q;
				if (q < _e && isDigit(*q))
				{
					while (q < _e && isDigit(*q))
						++q;
					p = q;
				}
			}
			return static_cast<size_t>(p - _b);
		}

		// Parses exactly _n characters (a numberPrefix match) as a double. False when they do not parse in full or the
		// value overflows; an underflow to a denormal or zero is accepted, as std::from_chars accepts it.
		bool parseDouble(const char* _p, const size_t _n, double& _out)
		{
			if (_n == 0)
				return false;
			const std::string buf(_p, _n);  // strtod_l needs a terminated string
			char* end = nullptr;
			errno = 0;
			const double v = strtodC(buf.c_str(), &end);
			if (end != buf.c_str() + buf.size())
				return false;
			if (errno == ERANGE && std::isinf(v))
				return false;
			_out = v;
			return true;
		}

		double leadingDouble(const std::string& _s)
		{
			double value = 0.0;
			return parseDouble(_s.data(), numberPrefix(_s.data(), _s.data() + _s.size()), value) ? value : 0.0;
		}

		int64_t doubleToInt64(const double _d)
		{
			if (std::isnan(_d))
				return 0;
			if (_d >= 9223372036854775807.0)
				return std::numeric_limits<int64_t>::max();
			if (_d <= -9223372036854775808.0)
				return std::numeric_limits<int64_t>::min();
			return static_cast<int64_t>(_d);
		}

		bool fitsInt(const int64_t _v)
		{
			return _v >= std::numeric_limits<int32_t>::min() && _v <= std::numeric_limits<int32_t>::max();
		}

		// Fifteen significant digits in %g form, which is what files written by earlier
		// builds contain. An integral result gets ".0" so that it still reads back as a
		// double.
		std::string formatDouble(const double _d)
		{
			if (!std::isfinite(_d))
				return "null";

			char buf[64];
			const int precision = std::abs(_d) >= 1e300 ? std::numeric_limits<double>::max_digits10 : 15;
			const auto result = std::to_chars(buf, buf + sizeof(buf), _d, std::chars_format::general, precision);
			if (result.ec != std::errc())
				return "null";
			std::string text(buf, result.ptr);
			bool looksIntegral = true;
			for (const char c : text)
			{
				if (c == '.' || c == 'e' || c == 'E')
				{
					looksIntegral = false;
					break;
				}
			}
			if (looksIntegral)
				text += ".0";
			return text;
		}

		void appendUtf8(std::string& _out, uint32_t _cp)
		{
			// A lone surrogate from a \u escape is kept as its three-byte form, so
			// that writing the string back yields the same escape.
			if (_cp > 0x10FFFF)
				_cp = 0xFFFD;

			if (_cp < 0x80)
			{
				_out += static_cast<char>(_cp);
			}
			else if (_cp < 0x800)
			{
				_out += static_cast<char>(0xC0 | (_cp >> 6));
				_out += static_cast<char>(0x80 | (_cp & 0x3F));
			}
			else if (_cp < 0x10000)
			{
				_out += static_cast<char>(0xE0 | (_cp >> 12));
				_out += static_cast<char>(0x80 | ((_cp >> 6) & 0x3F));
				_out += static_cast<char>(0x80 | (_cp & 0x3F));
			}
			else
			{
				_out += static_cast<char>(0xF0 | (_cp >> 18));
				_out += static_cast<char>(0x80 | ((_cp >> 12) & 0x3F));
				_out += static_cast<char>(0x80 | ((_cp >> 6) & 0x3F));
				_out += static_cast<char>(0x80 | (_cp & 0x3F));
			}
		}

		// Decodes one UTF-8 sequence starting at _pos and advances _pos past it. A byte
		// that does not start a well-formed sequence is taken as the code point of the
		// same value, so arbitrary bytes still survive a write.
		uint32_t nextCodePoint(const std::string& _s, size_t& _pos)
		{
			const auto lead = static_cast<unsigned char>(_s[_pos]);

			size_t extra;
			uint32_t cp;
			uint32_t minimum;

			if (lead < 0x80)                { ++_pos; return lead; }
			else if ((lead & 0xE0) == 0xC0) { extra = 1; cp = lead & 0x1F; minimum = 0x80; }
			else if ((lead & 0xF0) == 0xE0) { extra = 2; cp = lead & 0x0F; minimum = 0x800; }
			else if ((lead & 0xF8) == 0xF0) { extra = 3; cp = lead & 0x07; minimum = 0x10000; }
			else                            { ++_pos; return lead; }

			if (_pos + extra >= _s.size())
			{
				++_pos;
				return lead;
			}

			for (size_t k = 1; k <= extra; ++k)
			{
				const auto cont = static_cast<unsigned char>(_s[_pos + k]);
				if ((cont & 0xC0) != 0x80)
				{
					++_pos;
					return lead;
				}
				cp = (cp << 6) | (cont & 0x3F);
			}

			if (cp < minimum || cp > 0x10FFFF)
			{
				++_pos;
				return lead;
			}

			_pos += extra + 1;
			return cp;
		}

		void appendHexUnit(std::string& _out, const uint32_t _unit)
		{
			char buf[8];
			std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(_unit & 0xFFFF));
			_out += buf;
		}

		void appendQuoted(std::string& _out, const std::string& _s)
		{
			_out += '"';

			size_t pos = 0;
			while (pos < _s.size())
			{
				const uint32_t cp = nextCodePoint(_s, pos);

				switch (cp)
				{
				case '"':  _out += "\\\""; continue;
				case '\\': _out += "\\\\"; continue;
				case 0x07: _out += "\\a"; continue;
				case 0x08: _out += "\\b"; continue;
				case 0x0C: _out += "\\f"; continue;
				case 0x09: _out += "\\t"; continue;
				case 0x0D: _out += "\\r"; continue;
				case 0x0A: _out += "\\n"; continue;
				default: break;
				}

				if (cp >= 32 && cp <= 126)
				{
					_out += static_cast<char>(cp);
				}
				else if (cp >= 0x10000)
				{
					const uint32_t v = cp - 0x10000;
					appendHexUnit(_out, 0xD800 + (v >> 10));
					appendHexUnit(_out, 0xDC00 + (v & 0x3FF));
				}
				else
				{
					appendHexUnit(_out, cp);
				}
			}

			_out += '"';
		}

		class Writer
		{
		public:
			explicit Writer(const bool _singleLine) : m_singleLine(_singleLine) {}

			void write(const Value& _v, const int _indent)
			{
				switch (_v.getType())
				{
				case Value::Type::Void:   m_out += "null"; break;
				case Value::Type::Bool:   m_out += _v.toBool() ? "true" : "false"; break;
				case Value::Type::Int:
				case Value::Type::Int64:  m_out += std::to_string(_v.toInt64()); break;
				case Value::Type::Double: m_out += formatDouble(_v.toDouble()); break;
				case Value::Type::String: appendQuoted(m_out, _v.toString()); break;
				case Value::Type::Array:  writeArray(*_v.getArray(), _indent); break;
				case Value::Type::Object: writeObject(*_v.getProperties(), _indent); break;
				}
			}

			std::string& text() { return m_out; }

		private:
			void newline(const int _indent)
			{
				m_out += "\r\n";
				m_out.append(static_cast<size_t>(_indent), ' ');
			}

			void writeArray(const Value::Array& _a, const int _indent)
			{
				if (_a.empty())
				{
					m_out += "[]";
					return;
				}

				m_out += '[';
				for (size_t i = 0; i < _a.size(); ++i)
				{
					if (m_singleLine)
					{
						if (i)
							m_out += ", ";
					}
					else
					{
						if (i)
							m_out += ',';
						newline(_indent + 2);
					}
					write(_a[i], _indent + 2);
				}
				if (!m_singleLine)
					newline(_indent);
				m_out += ']';
			}

			void writeObject(const Value::Object& _o, const int _indent)
			{
				if (m_singleLine)
				{
					m_out += '{';
					for (size_t i = 0; i < _o.size(); ++i)
					{
						if (i)
							m_out += ", ";
						appendQuoted(m_out, _o[i].first);
						m_out += ": ";
						write(_o[i].second, _indent);
					}
					m_out += '}';
					return;
				}

				m_out += '{';
				for (size_t i = 0; i < _o.size(); ++i)
				{
					if (i)
						m_out += ',';
					newline(_indent + 2);
					appendQuoted(m_out, _o[i].first);
					m_out += ": ";
					write(_o[i].second, _indent + 2);
				}
				newline(_indent);
				m_out += '}';
			}

			const bool m_singleLine;
			std::string m_out;
		};

		class Reader
		{
		public:
			explicit Reader(const std::string& _text) : m_text(_text)
			{
				// tolerate a UTF-8 byte order mark
				if (m_text.size() >= 3 &&
					static_cast<unsigned char>(m_text[0]) == 0xEF &&
					static_cast<unsigned char>(m_text[1]) == 0xBB &&
					static_cast<unsigned char>(m_text[2]) == 0xBF)
				{
					m_pos = 3;
				}
			}

			// The document is a single object or array after optional white space.
			// Empty or all-white-space text reads as a void value, and whatever
			// follows the closing bracket is ignored, as earlier builds did.
			bool readDocument(Value& _out)
			{
				skipSpace();
				if (atEnd())
				{
					_out = Value();
					return true;
				}
				if (peek() != '{' && peek() != '[')
					return false;
				return readValue(_out, 0);
			}

		private:
			static constexpr int MaxDepth = 512;

			bool atEnd() const { return m_pos >= m_text.size(); }
			char peek() const { return m_text[m_pos]; }

			void skipSpace()
			{
				while (!atEnd())
				{
					const char c = peek();
					if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
						break;
					++m_pos;
				}
			}

			bool consume(const char _c)
			{
				skipSpace();
				if (atEnd() || peek() != _c)
					return false;
				++m_pos;
				return true;
			}

			// After a comma: if only white space separates it from _close, consumes both
			// and returns true.
			bool closesAfterComma(const char _close)
			{
				skipSpace();
				if (atEnd() || peek() != _close)
					return false;
				++m_pos;
				return true;
			}

			bool matchWord(const char* _word)
			{
				size_t n = 0;
				while (_word[n])
				{
					if (m_pos + n >= m_text.size() || m_text[m_pos + n] != _word[n])
						return false;
					++n;
				}
				m_pos += n;
				return true;
			}

			bool readValue(Value& _out, const int _depth)
			{
				if (_depth > MaxDepth)
					return false;

				skipSpace();
				if (atEnd())
					return false;

				const char c = peek();
				switch (c)
				{
				case '{': return readObject(_out, _depth);
				case '[': return readArray(_out, _depth);
				case '"':
				case '\'':
					{
						std::string s;
						if (!readString(s))
							return false;
						_out = Value(std::move(s));
						return true;
					}
				case 't':
					if (!matchWord("true"))
						return false;
					_out = Value(true);
					return true;
				case 'f':
					if (!matchWord("false"))
						return false;
					_out = Value(false);
					return true;
				case 'n':
					if (!matchWord("null"))
						return false;
					_out = Value();
					return true;
				default:
					if (c == '-' || isDigit(c))
						return readNumber(_out);
					return false;
				}
			}

			bool readObject(Value& _out, const int _depth)
			{
				++m_pos;	// '{'
				Value result = Value::makeObject();

				skipSpace();
				if (!atEnd() && peek() == '}')
				{
					++m_pos;
					_out = std::move(result);
					return true;
				}

				while (true)
				{
					skipSpace();
					if (atEnd() || peek() != '"')
						return false;

					std::string key;
					if (!readString(key))
						return false;

					if (!consume(':'))
						return false;

					Value member;
					if (!readValue(member, _depth + 1))
						return false;

					result.setProperty(key, std::move(member));

					skipSpace();
					if (atEnd())
						return false;
					if (peek() == ',')
					{
						++m_pos;
						// one trailing comma before the closing bracket is accepted
						if (closesAfterComma('}'))
							break;
						continue;
					}
					if (peek() == '}')
					{
						++m_pos;
						break;
					}
					return false;
				}

				_out = std::move(result);
				return true;
			}

			bool readArray(Value& _out, const int _depth)
			{
				++m_pos;	// '['
				Value result = Value::makeArray();

				skipSpace();
				if (!atEnd() && peek() == ']')
				{
					++m_pos;
					_out = std::move(result);
					return true;
				}

				while (true)
				{
					Value element;
					if (!readValue(element, _depth + 1))
						return false;
					result.add(std::move(element));

					skipSpace();
					if (atEnd())
						return false;
					if (peek() == ',')
					{
						++m_pos;
						// one trailing comma before the closing bracket is accepted
						if (closesAfterComma(']'))
							break;
						continue;
					}
					if (peek() == ']')
					{
						++m_pos;
						break;
					}
					return false;
				}

				_out = std::move(result);
				return true;
			}

			bool readHex4(uint32_t& _unit)
			{
				if (m_pos + 4 > m_text.size())
					return false;
				uint32_t v = 0;
				for (int k = 0; k < 4; ++k)
				{
					const char h = m_text[m_pos++];
					v <<= 4;
					if (h >= '0' && h <= '9')      v |= static_cast<uint32_t>(h - '0');
					else if (h >= 'a' && h <= 'f') v |= static_cast<uint32_t>(h - 'a' + 10);
					else if (h >= 'A' && h <= 'F') v |= static_cast<uint32_t>(h - 'A' + 10);
					else return false;
				}
				_unit = v;
				return true;
			}

			// Called with m_pos on the opening quote, which may be ' or ".
			bool readString(std::string& _out)
			{
				const char quote = m_text[m_pos++];
				_out.clear();

				while (true)
				{
					if (atEnd())
						return false;

					const char c = m_text[m_pos++];
					if (c == quote)
						return true;

					if (c != '\\')
					{
						_out += c;
						continue;
					}

					if (atEnd())
						return false;

					const char e = m_text[m_pos++];
					switch (e)
					{
					case '"':  _out += '"'; break;
					case '\'': _out += '\''; break;
					case '\\': _out += '\\'; break;
					case '/':  _out += '/'; break;
					case 'a':  _out += '\a'; break;
					case 'b':  _out += '\b'; break;
					case 'f':  _out += '\f'; break;
					case 'n':  _out += '\n'; break;
					case 'r':  _out += '\r'; break;
					case 't':  _out += '\t'; break;
					case 'u':
						{
							uint32_t unit;
							if (!readHex4(unit))
								return false;

							uint32_t cp = unit;
							if (unit >= 0xD800 && unit <= 0xDBFF)
							{
								// a high surrogate combines with a directly following \u low surrogate
								const size_t save = m_pos;
								uint32_t low;
								if (m_pos + 2 <= m_text.size() && m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u')
								{
									m_pos += 2;
									if (readHex4(low) && low >= 0xDC00 && low <= 0xDFFF)
										cp = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
									else
										m_pos = save;
								}
							}
							appendUtf8(_out, cp);
						}
						break;
					default:
						// an unknown escape stands for the character itself
						_out += e;
						break;
					}
				}
			}

			bool readNumber(Value& _out)
			{
				const size_t start = m_pos;
				bool isFloat = false;

				if (peek() == '-')
					++m_pos;

				if (atEnd() || !isDigit(peek()))
					return false;
				while (!atEnd() && isDigit(peek()))
					++m_pos;

				if (!atEnd() && peek() == '.')
				{
					// digits after the point are optional: "1." reads as 1.0
					isFloat = true;
					++m_pos;
					while (!atEnd() && isDigit(peek()))
						++m_pos;
				}

				if (!atEnd() && (peek() == 'e' || peek() == 'E'))
				{
					isFloat = true;
					++m_pos;
					if (!atEnd() && (peek() == '+' || peek() == '-'))
						++m_pos;
					if (atEnd() || !isDigit(peek()))
						return false;
					while (!atEnd() && isDigit(peek()))
						++m_pos;
				}

				const std::string token = m_text.substr(start, m_pos - start);

				if (!isFloat)
				{
					int64_t i64 = 0;
					const auto parsed = std::from_chars(token.data(), token.data() + token.size(), i64, 10);
					if (parsed.ec == std::errc() && parsed.ptr == token.data() + token.size())
					{
						_out = fitsInt(i64) ? Value(static_cast<int>(i64)) : Value(i64);
						return true;
					}
					// Integers outside int64 are retained as doubles when representable.
				}

				double value = 0.0;
				if (!parseDouble(token.data(), token.size(), value) || !std::isfinite(value))
					return false;
				_out = Value(value);
				return true;
			}

			const std::string& m_text;
			size_t m_pos = 0;
		};
	}

	Value::Value(const bool _value) : m_type(Type::Bool), m_bool(_value) {}
	Value::Value(const int _value) : m_type(Type::Int), m_int(_value) {}
	Value::Value(const int64_t _value) : m_type(Type::Int64), m_int(_value) {}
	Value::Value(const double _value) : m_type(Type::Double), m_double(_value) {}
	Value::Value(std::string _value) : m_type(Type::String), m_string(std::move(_value)) {}
	Value::Value(const char* _value) : m_type(Type::String), m_string(_value ? _value : "") {}
	Value::Value(Array _value) : m_type(Type::Array), m_array(std::move(_value)) {}

	Value Value::makeArray()
	{
		return Value(Array{});
	}

	Value Value::makeObject()
	{
		Value v;
		v.m_type = Type::Object;
		return v;
	}

	const Value& Value::operator[](const std::string& _key) const
	{
		const auto* v = find(_key);
		return v ? *v : g_voidValue;
	}

	const Value* Value::find(const std::string& _key) const
	{
		if (!isObject())
			return nullptr;
		for (const auto& [key, value] : m_object)
		{
			if (key == _key)
				return &value;
		}
		return nullptr;
	}

	void Value::setProperty(const std::string& _key, Value _value)
	{
		// a void value turns into an object on first use; other kinds are left alone
		if (isVoid())
			m_type = Type::Object;
		if (!isObject())
			return;

		for (auto& [key, value] : m_object)
		{
			if (key == _key)
			{
				value = std::move(_value);
				return;
			}
		}
		m_object.emplace_back(_key, std::move(_value));
	}

	void Value::add(Value _value)
	{
		// a void value turns into an array on first use; other kinds are left alone
		if (isVoid())
			m_type = Type::Array;
		if (!isArray())
			return;
		m_array.push_back(std::move(_value));
	}

	std::string Value::toString() const
	{
		switch (m_type)
		{
		case Type::String: return m_string;
		case Type::Bool:   return m_bool ? "true" : "false";
		case Type::Int:
		case Type::Int64:  return std::to_string(m_int);
		case Type::Double: return formatDouble(m_double);
		case Type::Void:
		case Type::Array:
		case Type::Object:
			break;
		}
		return {};
	}

	int Value::toInt() const
	{
		return clampToInt(toInt64());
	}

	int64_t Value::toInt64() const
	{
		switch (m_type)
		{
		case Type::Bool:   return m_bool ? 1 : 0;
		case Type::Int:
		case Type::Int64:  return m_int;
		case Type::Double: return doubleToInt64(m_double);
		case Type::String: return leadingInteger(m_string);
		case Type::Void:
		case Type::Array:
		case Type::Object:
			break;
		}
		return 0;
	}

	double Value::toDouble() const
	{
		switch (m_type)
		{
		case Type::Bool:   return m_bool ? 1.0 : 0.0;
		case Type::Int:
		case Type::Int64:  return static_cast<double>(m_int);
		case Type::Double: return m_double;
		case Type::String: return leadingDouble(m_string);
		case Type::Void:
		case Type::Array:
		case Type::Object:
			break;
		}
		return 0.0;
	}

	bool Value::toBool() const
	{
		switch (m_type)
		{
		case Type::Bool:   return m_bool;
		case Type::Int:
		case Type::Int64:  return m_int != 0;
		case Type::Double: return m_double != 0.0;
		case Type::Array:
		case Type::Object: return true;
		case Type::Void:   return false;
		case Type::String:
			{
				size_t first = 0;
				size_t last = m_string.size();
				while (first < last && isAsciiSpace(m_string[first]))
					++first;
				while (last > first && isAsciiSpace(m_string[last - 1]))
					--last;

				std::string word;
				for (size_t i = first; i < last; ++i)
					word += asciiLower(m_string[i]);

				if (word == "true" || word == "yes")
					return true;
				return leadingInteger(m_string) != 0;
			}
		}
		return false;
	}

	bool parse(Value& _result, const std::string& _text)
	{
		Value parsed;
		Reader reader(_text);
		if (!reader.readDocument(parsed))
		{
			_result = Value();
			return false;
		}
		_result = std::move(parsed);
		return true;
	}

	Value parse(const std::string& _text)
	{
		Value v;
		parse(v, _text);
		return v;
	}

	bool parseFile(Value& _result, const std::string& _filename)
	{
		std::ifstream file(_filename, std::ios::binary);
		if (!file)
		{
			_result = Value();
			return false;
		}
		std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (file.bad())
		{
			_result = Value();
			return false;
		}
		return parse(_result, text);
	}

	std::string toString(const Value& _value, const bool _allOnOneLine)
	{
		Writer writer(_allOnOneLine);
		writer.write(_value, 0);
		return std::move(writer.text());
	}
}
