#pragma once

// Pulp build: replaces source/framework/framework/jucePluginEditorLib/pluginEntry.h.
//
// FinalProcessor is the upstream one. TUS_PLUGIN_ENTRY defines gmCreateProcessor() instead of the original framework's
// createPluginFilter(): the Pulp format adapter (pulpPluginFormat/gmFormatProcessor) calls it for the
// product's processor.

#include "pluginProcessor.h"

#include <memory>

namespace jucePluginEditorLib
{
	// The most derived processor of every product. Its destructor runs before the members of the product processor
	// are destroyed, and the editor and the patch manager use them, so both go here. Never move this into the base
	// destructor: the asserts in ~Processor would become a use-after-free
	template<class T> class FinalProcessor final : public T
	{
	public:
		~FinalProcessor() override
		{
			this->destroyEditorState();
			this->destroyPatchManager();
		}
	};
}

// the product's processor, constructed and finished; one product per binary
std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

// the plugin entry point of a product, T is its processor
#define TUS_PLUGIN_ENTRY(T)															\
	std::unique_ptr<pluginLib::Processor> gmCreateProcessor()						\
	{																				\
		auto processor = std::make_unique<jucePluginEditorLib::FinalProcessor<T>>();	\
		processor->finishConstruction();											\
		return processor;															\
	}
