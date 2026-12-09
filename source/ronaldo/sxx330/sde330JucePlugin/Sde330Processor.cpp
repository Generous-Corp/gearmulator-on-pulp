#include "Sde330Processor.h"
#include "sxxJucePlugin/sxxPluginEditorState.h"
#include "skins.h"

#include "jucePluginEditorLib/pluginEntry.h"

// ReSharper disable once CppUnusedIncludeDirective
#include "BinaryData.h"
#include "jucePluginLib/processorPropertiesInit.h"

Sde330Processor::Sde330Processor() :
	Processor(BusesProperties()
	          .withOutput("Out AB", pluginLib::stereoBus(), true)
	          .withInput("Input", pluginLib::stereoBus(), true)
		, legacyConfigOptions("DSP56300Emulator_Sde330")
		, pluginLib::initProcessorProperties()
		, sxxLib::DeviceType::Sde)
{
}

Sde330Processor::~Sde330Processor() = default;

jucePluginEditorLib::PluginEditorState* Sde330Processor::createEditorState()
{
	return new sxxJucePlugin::PluginEditorState(*this, g_includedSkins);
}

TUS_PLUGIN_ENTRY(Sde330Processor)
