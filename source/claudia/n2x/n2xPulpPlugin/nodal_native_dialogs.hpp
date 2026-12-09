#pragma once

// Native dialogs that Pulp's SDK has no API for in a plug-in (macOS): a message
// box (pulp::view::AlertWindow needs a WindowHost factory, which a plug-in does
// not have), choosing several folders (pulp::platform::FileDialog::choose_folder
// takes one), and revealing a file in Finder. Main thread only.

#include <string>
#include <vector>

namespace pulp_importer_native_nodal::native_dialogs {
// buttons: "OK"; "Yes"/"No"; "OK"/"Cancel". Returns true for the first.
bool message(int kind /*0 ok, 1 yes/no, 2 ok/cancel*/, const std::string& header, const std::string& message);
std::vector<std::string> choose_folders(const std::string& title, const std::string& initialPath, bool multiple);
void reveal(const std::string& path);
}  // namespace pulp_importer_native_nodal::native_dialogs
