#include "Srv330Processor.h"
#include "sxxJucePlugin/sxxPluginEditorState.h"
#include "skins.h"

#include "jucePluginEditorLib/pluginEntry.h"

// ReSharper disable once CppUnusedIncludeDirective
#include "BinaryData.h"
#include "jucePluginLib/processorPropertiesInit.h"

Srv330Processor::Srv330Processor() :
	Processor(BusesProperties()
	          .withOutput("Out AB", pluginLib::stereoBus(), true)
	          .withInput("Input", pluginLib::stereoBus(), true)
		, legacyConfigOptions("DSP56300Emulator_Srv330")
		, pluginLib::initProcessorProperties()
		, sxxLib::DeviceType::Srv)
{
}

Srv330Processor::~Srv330Processor() = default;

jucePluginEditorLib::PluginEditorState* Srv330Processor::createEditorState()
{
	return new sxxJucePlugin::PluginEditorState(*this, g_includedSkins);
}

TUS_PLUGIN_ENTRY(Srv330Processor)
