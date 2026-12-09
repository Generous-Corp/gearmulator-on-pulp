#include "Sdx330Processor.h"
#include "sxxJucePlugin/sxxPluginEditorState.h"
#include "skins.h"

#include "jucePluginEditorLib/pluginEntry.h"

// ReSharper disable once CppUnusedIncludeDirective
#include "BinaryData.h"
#include "jucePluginLib/processorPropertiesInit.h"

Sdx330Processor::Sdx330Processor() :
	Processor(BusesProperties()
	          .withOutput("Out AB", pluginLib::stereoBus(), true)
	          .withInput("Input", pluginLib::stereoBus(), true)
		, legacyConfigOptions("DSP56300Emulator_Sdx330")
		, pluginLib::initProcessorProperties()
		, sxxLib::DeviceType::Sdx)
{
}

Sdx330Processor::~Sdx330Processor() = default;

jucePluginEditorLib::PluginEditorState* Sdx330Processor::createEditorState()
{
	return new sxxJucePlugin::PluginEditorState(*this, g_includedSkins);
}

TUS_PLUGIN_ENTRY(Sdx330Processor)
