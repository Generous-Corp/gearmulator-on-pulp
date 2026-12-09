#include "midiLearnPreset.h"

#include "synthLib/midiTypes.h"

#include "baseLib/filesystem.h"

namespace pluginLib
{
	MidiLearnPreset::MidiLearnPreset(std::string _name)
		: m_name(std::move(_name))
	{
	}

	void MidiLearnPreset::addMapping(const MidiLearnMapping& _mapping)
	{
		m_mappings.push_back(_mapping);
	}

	void MidiLearnPreset::removeMapping(size_t _index)
	{
		if (_index < m_mappings.size())
			m_mappings.erase(m_mappings.begin() + static_cast<ptrdiff_t>(_index));
	}

	void MidiLearnPreset::clearMappings()
	{
		m_mappings.clear();
	}

	const MidiLearnMapping* MidiLearnPreset::findMapping(MidiLearnMapping::Type _type, uint8_t _channel, uint8_t _controller) const
	{
		for (const auto& mapping : m_mappings)
		{
			if (mapping.matchesMidiEvent(_type, _channel, _controller))
				return &mapping;
		}
		return nullptr;
	}

	const MidiLearnMapping* MidiLearnPreset::findMapping(const synthLib::SMidiEvent& _event) const
	{
		for (const auto& mapping : m_mappings)
		{
			if (mapping.matchesMidiEvent(_event))
				return &mapping;
		}
		return nullptr;
	}

	std::vector<const MidiLearnMapping*> MidiLearnPreset::findMappingsByParam(const std::string& _paramName) const
	{
		std::vector<const MidiLearnMapping*> result;
		for (const auto& mapping : m_mappings)
		{
			if (mapping.paramName == _paramName)
				result.push_back(&mapping);
		}
		return result;
	}

	baseLib::json::Value MidiLearnPreset::toJson() const
	{
		auto obj = baseLib::json::Value::makeObject();

		obj.setProperty("name", m_name);
		obj.setProperty("version", 1);

		auto mappingsArray = baseLib::json::Value::makeArray();
		for (const auto& mapping : m_mappings)
		{
			mappingsArray.add(mapping.toJson());
		}
		obj.setProperty("mappings", std::move(mappingsArray));
		obj.setProperty("defaultFeedbackTargets", static_cast<int>(m_defaultFeedbackTargets));

		return obj;
	}

	bool MidiLearnPreset::fromJson(const baseLib::json::Value& _json)
	{
		if (!_json.isObject())
			return false;

		m_name = _json["name"].toString();

		const auto version = _json["version"].toInt();
		if (version != 1)
			return false; // Unsupported version

		m_mappings.clear();

		if (const auto* mappingsArray = _json["mappings"].getArray())
		{
			for (const auto& mappingVar : *mappingsArray)
			{
				m_mappings.push_back(MidiLearnMapping::fromJson(mappingVar));
			}
		}

		if (_json.find("defaultFeedbackTargets"))
			m_defaultFeedbackTargets = static_cast<uint8_t>(_json["defaultFeedbackTargets"].toInt());

		return true;
	}

	bool MidiLearnPreset::saveToFile(const std::string& _filename) const
	{
		const auto jsonString = baseLib::json::toString(toJson(), false); // true = all on one line, but we want it pretty-printed

		return baseLib::filesystem::atomicReplace(_filename, reinterpret_cast<const uint8_t*>(jsonString.data()), jsonString.size());
	}

	bool MidiLearnPreset::loadFromFile(const std::string& _filename)
	{
		baseLib::json::Value json;
		if (!baseLib::json::parseFile(json, _filename))
			return false;

		return fromJson(json);
	}

	bool MidiLearnPreset::operator==(const MidiLearnPreset& _other) const
	{
		// Compare mappings only, not names
		if (m_mappings.size() != _other.m_mappings.size())
			return false;

		for (size_t i = 0; i < m_mappings.size(); ++i)
		{
			const auto& a = m_mappings[i];
			const auto& b = _other.m_mappings[i];

			if (a.type != b.type ||
			    a.channel != b.channel ||
			    a.part != b.part ||
			    a.controller != b.controller ||
			    a.paramName != b.paramName ||
			    a.mode != b.mode ||
			    a.feedbackTargets != b.feedbackTargets ||
			    a.invert != b.invert)
			{
				return false;
			}
		}

		return true;
	}
}
