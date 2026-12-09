#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace baseLib::json
{
	// A JSON value whose objects keep their keys in insertion order.
	//
	// Settings files written by earlier releases must read back and rewrite
	// byte-identically. Hence:
	// - objects preserve the order in which properties were first set; setting an
	//   existing key replaces its value in place,
	// - integers that fit into 31 bits parse as Int, larger ones as Int64,
	// - toString() writes a fixed layout: two-space indentation, "\r\n" line
	//   breaks, characters outside 32..126 escaped as lower-case \uXXXX
	//   (UTF-16 surrogates above U+FFFF), and an empty object written as "{"
	//   newline indent "}".
	class Value
	{
	public:
		enum class Type : uint8_t
		{
			Void,
			Bool,
			Int,
			Int64,
			Double,
			String,
			Array,
			Object
		};

		using Array = std::vector<Value>;
		using Property = std::pair<std::string, Value>;
		using Object = std::vector<Property>;

		Value() = default;
		Value(bool _value);
		Value(int _value);
		Value(int64_t _value);
		Value(double _value);
		Value(std::string _value);
		Value(const char* _value);
		Value(Array _value);

		static Value makeArray();
		static Value makeObject();

		Type getType() const { return m_type; }

		bool isVoid() const { return m_type == Type::Void; }
		bool isBool() const { return m_type == Type::Bool; }
		bool isInt() const { return m_type == Type::Int; }
		bool isInt64() const { return m_type == Type::Int64; }
		bool isDouble() const { return m_type == Type::Double; }
		bool isString() const { return m_type == Type::String; }
		bool isArray() const { return m_type == Type::Array; }
		bool isObject() const { return m_type == Type::Object; }

		// Object access. operator[] yields a void value when this is not an object
		// or has no such key.
		const Value& operator[](const std::string& _key) const;
		const Value* find(const std::string& _key) const;
		void setProperty(const std::string& _key, Value _value);
		const Object* getProperties() const { return isObject() ? &m_object : nullptr; }

		// Array access
		const Array* getArray() const { return isArray() ? &m_array : nullptr; }
		void add(Value _value);

		// Conversions: a string converts to a number by parsing its
		// leading integer, a number converts to its decimal text, void is "" or 0.
		// toBool: a string is true for "true" or "yes" (any case, spaces trimmed) or a
		// non-zero leading integer; an array or object is true.
		std::string toString() const;
		int toInt() const;
		int64_t toInt64() const;
		double toDouble() const;
		bool toBool() const;

	private:
		Type m_type = Type::Void;
		bool m_bool = false;
		int64_t m_int = 0;
		double m_double = 0.0;
		std::string m_string;
		Array m_array;
		Object m_object;
	};

	// Parses a JSON object or array. Returns false and leaves _result void on a
	// syntax error.
	bool parse(Value& _result, const std::string& _text);
	Value parse(const std::string& _text);

	// Reads and parses a file. A missing or unreadable file yields false.
	bool parseFile(Value& _result, const std::string& _filename);

	std::string toString(const Value& _value, bool _allOnOneLine = false);
}
