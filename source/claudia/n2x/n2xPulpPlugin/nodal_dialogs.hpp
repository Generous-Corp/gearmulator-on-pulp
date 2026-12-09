#pragma once

// The patch manager's dialogs: message boxes, file choosers and "reveal in Finder",
// as the original opens them (juceUiLib MessageBox: framework NativeMessageBox and
// FileChooser). Native ones open from the main thread's run loop, never inside an
// RmlUi event. Headless (the probe seam, as the original's MCP set_headless_dialogs)
// they are only recorded and wait for an answer.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal::dialogs {

enum class Type { Ok, YesNo, OkCancel, File };

struct FileDesc {
  std::string title;
  std::string initialPath;
  std::string patterns;  // "*.syx"
  bool save = false;
  bool folders = false;
  bool multiple = false;
};

void set_headless(bool headless);
bool headless();

// `done(true)` for Yes/Ok
void show_message(Type type, const std::string& header, const std::string& message, std::function<void(bool)> done);
// `done` gets the chosen paths, empty when cancelled
void show_file(const FileDesc& desc, std::function<void(const std::vector<std::string>&)> done);
void reveal(const std::string& path);

// headless: what get_dialogs reports, as JSON; answering closes a dialog and continues its flow
std::string to_json();
bool answer(uint32_t id, bool yes);
bool answer_files(uint32_t id, const std::vector<std::string>& files);

}  // namespace pulp_importer_native_nodal::dialogs
