#include "midiLearnManager.h"

#include "baseLib/filesystem.h"

#include <filesystem>

namespace pluginLib
{
	MidiLearnManager::MidiLearnManager(std::string _presetsDirectory)
		: m_presetsDirectory(std::move(_presetsDirectory))
	{
		while (m_presetsDirectory.size() > 1 && (m_presetsDirectory.back() == '/' || m_presetsDirectory.back() == '\\'))
			m_presetsDirectory.pop_back();

		// Ensure presets directory exists
		baseLib::filesystem::createDirectory(m_presetsDirectory);
	}

	std::vector<std::string> MidiLearnManager::getPresetNames() const
	{
		std::vector<std::string> names;

		std::vector<std::string> files;
		if (!baseLib::filesystem::getDirectoryEntries(files, m_presetsDirectory + '/'))
			return names;

		for (const auto& file : files)
		{
			if (!baseLib::filesystem::isFile(file))
				continue;
			// any name ending in .json, in any case, hidden ones included; a leading dot does not
			// start an extension, so ".json" is listed as ".json"
			const auto name = baseLib::filesystem::getFilenameWithoutPath(file);
			if (name.size() < 5 || baseLib::filesystem::lowercase(name.substr(name.size() - 5)) != ".json")
				continue;
			const auto dot = name.find_last_of('.');
			names.push_back(dot == 0 ? name : name.substr(0, dot));
		}

		return names;
	}

	std::string MidiLearnManager::getPresetFile(const std::string& _presetName) const
	{
		// a name may hold separators and "..", which resolve against the presets directory
		const auto path = std::filesystem::u8path(m_presetsDirectory + '/' + _presetName + ".json").lexically_normal();
		const auto u8 = path.u8string();	// std::string before C++20, std::u8string from it
		return std::string(u8.begin(), u8.end());
	}

	bool MidiLearnManager::savePreset(const std::string& _name, const MidiLearnPreset& _preset)
	{
		return _preset.saveToFile(getPresetFile(_name));
	}

	bool MidiLearnManager::loadPreset(const std::string& _name, MidiLearnPreset& _preset)
	{
		return _preset.loadFromFile(getPresetFile(_name));
	}

	bool MidiLearnManager::deletePreset(const std::string& _name)
	{
		const auto file = getPresetFile(_name);
		if (!baseLib::filesystem::isFile(file))
			return false;

		return baseLib::filesystem::remove(file);
	}

	bool MidiLearnManager::renamePreset(const std::string& _oldName, const std::string& _newName)
	{
		const auto oldFile = getPresetFile(_oldName);
		const auto newFile = getPresetFile(_newName);

		if (!baseLib::filesystem::isFile(oldFile) || baseLib::filesystem::isFile(newFile))
			return false;

		// something that is not a file in the way, an empty directory say, is replaced
		std::error_code ec;
		const auto target = std::filesystem::u8path(newFile);
		if (std::filesystem::exists(target, ec))
			std::filesystem::remove(target, ec);

		return baseLib::filesystem::moveFile(oldFile, newFile);
	}

	std::string MidiLearnManager::createUniquePresetName(const std::string& _baseName) const
	{
		auto name = _baseName;
		int counter = 1;

		while (baseLib::filesystem::isFile(getPresetFile(name)))
		{
			name = _baseName + " (" + std::to_string(counter) + ")";
			++counter;
		}

		return name;
	}
}
