#include "pulpParameterHost.h"

namespace pulpPluginLib
{
	uint32_t auParameterId(const std::string& _parameterId)
	{
		uint32_t value = 0;
		for (const char c : _parameterId)
			value = 31 * value + static_cast<uint8_t>(c);
		return value & 0x7fffffffu;
	}

	void PulpParameterHost::addGroup(const std::string& _id, const std::string& _name, std::vector<std::unique_ptr<pluginLib::Parameter>>&& _parameters)
	{
		m_groups.push_back({_id, _name});
		for (auto& p : _parameters)
		{
			Entry e;
			e.parameter = p.get();
			e.auId = auParameterId(p->getParameterID());
			e.groupId = _id;
			e.groupName = _name;
			p->setHost(this, static_cast<int>(m_entries.size()));
			m_entries.push_back(std::move(e));
			m_owned.push_back(std::move(p));
		}
		_parameters.clear();
	}

	void PulpParameterHost::beginGesture(const pluginLib::Parameter& _parameter)
	{
		if (onBeginGesture)
			onBeginGesture(_parameter);
	}

	void PulpParameterHost::endGesture(const pluginLib::Parameter& _parameter)
	{
		if (onEndGesture)
			onEndGesture(_parameter);
	}

	void PulpParameterHost::valueChanged(const pluginLib::Parameter& _parameter, const float _normalisedValue)
	{
		if (onValueChanged)
			onValueChanged(_parameter, _normalisedValue);
	}
}
