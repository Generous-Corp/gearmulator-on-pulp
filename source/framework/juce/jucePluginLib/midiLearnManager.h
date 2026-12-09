#pragma once

#include "midiLearnPreset.h"

#include <string>
#include <vector>

namespace pluginLib
{
	// Manages MIDI Learn presets for a specific plugin type
	// Handles preset file I/O and provides preset list management
	class MidiLearnManager
	{
	public:
		explicit MidiLearnManager(std::string _presetsDirectory);

		// Preset file management
		std::vector<std::string> getPresetNames() const;
		std::string getPresetFile(const std::string& _presetName) const;
		
		bool savePreset(const std::string& _name, const MidiLearnPreset& _preset);
		bool loadPreset(const std::string& _name, MidiLearnPreset& _preset);
		bool deletePreset(const std::string& _name);
		bool renamePreset(const std::string& _oldName, const std::string& _newName);
		
		std::string createUniquePresetName(const std::string& _baseName) const;

		const std::string& getPresetsDirectory() const { return m_presetsDirectory; }

	private:
		std::string m_presetsDirectory;
	};
}
