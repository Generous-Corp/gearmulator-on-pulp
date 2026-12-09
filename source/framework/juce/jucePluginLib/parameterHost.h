#pragma once

#include <memory>
#include <string>
#include <vector>

namespace pluginLib
{
	class Parameter;

	// Where Controller::registerParams publishes the host-visible parameters. Groups arrive in
	// the order the host must show them, each with its parameters in order; the host takes
	// ownership. parameterHostJuce.h implements it over a juce::AudioProcessor.
	class ParameterHost
	{
	public:
		virtual ~ParameterHost() = default;

		virtual void addGroup(const std::string& _id, const std::string& _name, std::vector<std::unique_ptr<Parameter>>&& _parameters) = 0;
	};
}
