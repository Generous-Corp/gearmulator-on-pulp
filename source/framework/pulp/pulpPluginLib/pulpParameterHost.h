#pragma once

// The Pulp lane's pluginLib::ParameterHost: what Controller::registerParams publishes, kept as the
// host-visible list (group, AU parameter id, name) in registration order, with each parameter's host
// side (gestures, value changes) forwarded to callbacks the product's format adapter sets (N6c). Free
// of framework and of Pulp's state types, so that the adapter does the one translation to ParamInfo.

#include "jucePluginLib/parameter.h"
#include "jucePluginLib/parameterHost.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pulpPluginLib
{
	// The AU parameter id the original build gives a parameter: the 31-polynomial hash of its id string,
	// sign bit cleared. Measured against the original's 362 parameters.
	uint32_t auParameterId(const std::string& _parameterId);

	class PulpParameterHost final : public pluginLib::ParameterHost, public pluginLib::Parameter::Host
	{
	public:
		struct Entry
		{
			pluginLib::Parameter* parameter = nullptr;
			uint32_t auId = 0;
			std::string groupId;
			std::string groupName;
		};

		struct Group
		{
			std::string id;
			std::string name;
		};

		std::function<void(const pluginLib::Parameter&)> onBeginGesture;
		std::function<void(const pluginLib::Parameter&)> onEndGesture;
		std::function<void(const pluginLib::Parameter&, float)> onValueChanged;

		void addGroup(const std::string& _id, const std::string& _name, std::vector<std::unique_ptr<pluginLib::Parameter>>&& _parameters) override;

		void beginGesture(const pluginLib::Parameter& _parameter) override;
		void endGesture(const pluginLib::Parameter& _parameter) override;
		void valueChanged(const pluginLib::Parameter& _parameter, float _normalisedValue) override;

		// host order: groups as added, parameters in each group as given
		const std::vector<Entry>& getEntries() const { return m_entries; }
		const std::vector<Group>& getGroups() const { return m_groups; }

	private:
		std::vector<Group> m_groups;
		std::vector<Entry> m_entries;
		std::vector<std::unique_ptr<pluginLib::Parameter>> m_owned;
	};
}
