#pragma once

#include <string>
#include <vector>

namespace jucePluginEditorLib
{
	// The plug-in's settings file: string values by key, read and written by the editor and its
	// pages. Implemented once per frontend (configJuce.cpp: JUCE's PropertiesFile). The typed
	// setters keep the frontend's own text form for each type, so files stay compatible.
	class Config
	{
	public:
		virtual ~Config() = default;

		virtual std::string getValue(const std::string& _key, const std::string& _default = {}) const = 0;
		virtual bool getBoolValue(const std::string& _key, bool _default) const = 0;
		virtual int getIntValue(const std::string& _key, int _default) const = 0;
		virtual double getDoubleValue(const std::string& _key, double _default) const = 0;
		virtual bool containsKey(const std::string& _key) const = 0;
		virtual std::vector<std::string> getKeys() const = 0;

		virtual void setValue(const std::string& _key, const std::string& _value) = 0;
		void setValue(const std::string& _key, const char* _value) { setValue(_key, std::string(_value)); }
		virtual void setValue(const std::string& _key, bool _value) = 0;
		virtual void setValue(const std::string& _key, int _value) = 0;
		virtual void setValue(const std::string& _key, double _value) = 0;
		virtual void removeValue(const std::string& _key) = 0;

		// writes the file if anything changed; false if that failed
		virtual bool saveIfNeeded() = 0;
	};
}
