#pragma once

#include <string>

namespace jucePluginEditorLib::userDataBackup
{
	// A build that reads and writes the original product's files (GM_PULP_SHARE_ORIGINAL_SETTINGS on) first keeps a
	// copy of what the user had: the first time it runs against a product's data folder, before it writes anything,
	// it copies the folder's config/ (the settings file, MIDI learn and MIDI matrix presets) and patchmanager/ (the
	// patch database) into "<data folder>pulp-backup-<YYYY-MM-DD-HHMMSS>/", in the same layout.
	//
	// Once only: a data folder that holds any pulp-backup-* folder is never backed up again, so a later run neither
	// adds a backup nor touches the existing one. Nothing is deleted or moved, in the data folder or the backup. The
	// copy is made under a temporary name and renamed when complete, so an interrupted copy is not taken for a
	// backup (it is left in place, and the next run makes a complete one).
	//
	// Returns the backup folder it made, or an empty string when there was nothing to do (a backup exists, or the
	// data folder does not exist yet: a first install has nothing to keep) or the copy failed.
	std::string backupOnce(const std::string& _dataFolder);

	// the name prefix every backup folder starts with
	constexpr const char* g_prefix = "pulp-backup-";
}
