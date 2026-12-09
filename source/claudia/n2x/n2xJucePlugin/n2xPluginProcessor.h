#pragma once

#include "jucePluginEditorLib/pluginProcessor.h"

namespace n2xJucePlugin
{
	class AudioPluginAudioProcessor : public jucePluginEditorLib::Processor
	{
	public:
	    AudioPluginAudioProcessor();

	    jucePluginEditorLib::PluginEditorState* createEditorState() override;
	    synthLib::Device* newDevice(const synthLib::DeviceCreateParams& _params) override;
		void getRemoteDeviceParams(synthLib::DeviceCreateParams& _params) const override;

	    pluginLib::Controller* createController() override;

	    AudioPluginAudioProcessor(const AudioPluginAudioProcessor&) = delete;
	    AudioPluginAudioProcessor& operator=(const AudioPluginAudioProcessor&) = delete;
	};
}
