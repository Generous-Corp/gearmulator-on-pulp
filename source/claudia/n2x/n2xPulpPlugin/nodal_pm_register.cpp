#include "nodal_pm_register.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <vector>

#include "baseLib/filesystem.h"
#include "jucePluginLib/patchdb/db.h"
#include "n2xJucePlugin/n2xPatchDbLogic.h"

namespace pulp_importer_native_nodal {
namespace {

using namespace pluginLib::patchDB;

class RegisterDb final : public DB {
 public:
  explicit RegisterDb(const std::string& dir) : DB(dir) { startLoaderThread(); }
  ~RegisterDb() override { stopLoaderThread(); }

  bool requestPatchForPart(Data&, uint32_t, uint64_t) override { return false; }
  bool loadRomData(DataList&, uint32_t, uint32_t) override { return false; }
  PatchPtr initializePatch(Data&& sysex, const std::string& name) override {
    return n2xJucePlugin::patchDbLogic::initializePatch(std::move(sysex), name);
  }
  Data applyModifications(const PatchPtr& patch, const pluginLib::FileType& type,
                          pluginLib::ExportType exportType) const override {
    return n2xJucePlugin::patchDbLogic::applyModifications(patch, type, exportType);
  }
  void processDirty(const Dirty& dirty) override {
    for (const auto& e : dirty.errors) error = e;
  }

  void wait_idle() {
    int quiet = 0;
    while (quiet < 5) {
      uiProcess();
      quiet = (isScanning() || isLoading()) ? 0 : quiet + 1;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    uiProcess();
  }

  DataSourceNodePtr find_folder(const std::string& name) {
    std::vector<DataSourceNodePtr> sources;
    getDataSources(sources);
    for (const auto& ds : sources)
      if (ds->type == SourceType::Folder && ds->name == name) return ds;
    return {};
  }

  std::string error;
};

std::size_t patch_count(const DataSourceNodePtr& ds) {
  if (!ds) return 0;
  std::size_t n = ds->patches.size();
  for (const auto& child : ds->getChildren()) n += patch_count(child.lock());
  return n;
}

}  // namespace

std::string nodal_pm_data_folder() {
  constexpr const char* vendor = "The Usual Suspects";
  constexpr const char* product = "NodalRed2x";
  std::string root;
  if (const auto* override_folder = std::getenv("TUS_DATA_FOLDER"); override_folder && *override_folder)
    root = baseLib::filesystem::validatePath(override_folder);
  else
    root = baseLib::filesystem::getSpecialFolderPath(baseLib::filesystem::SpecialFolderType::UserDocuments);
  return baseLib::filesystem::validatePath(
      baseLib::filesystem::validatePath(root + vendor + '/' + product + '/') + "patchmanager/");
}

NodalPmRegisterResult nodal_pm_register_folder(const std::string& data_folder, const std::string& presets,
                                               const std::optional<uint32_t> midi_bank) {
  NodalPmRegisterResult result;
  std::error_code ec;
  if (!std::filesystem::is_directory(presets, ec)) {
    result.error = "not a folder: " + presets;
    return result;
  }
  // the name the original stores for a folder its "Add folder" adds: absolute, no trailing separator
  auto name = std::filesystem::absolute(presets, ec).lexically_normal().string();
  while (name.size() > 1 && name.back() == '/') name.pop_back();
  std::filesystem::create_directories(data_folder, ec);

  RegisterDb db(data_folder);
  db.wait_idle();
  auto ds = db.find_folder(name);
  if (!ds) {
    DataSource folder;
    folder.type = SourceType::Folder;
    folder.origin = DataSourceOrigin::Manual;
    folder.name = name;
    db.addDataSource(folder);
    db.wait_idle();
    ds = db.find_folder(name);
    result.added = true;
  }
  if (ds && midi_bank && ds->midiBankNumber != *midi_bank) {
    if (!db.setDataSourceMidiBankNumber(ds, *midi_bank)) {
      result.error = "could not assign MIDI bank " + std::to_string(*midi_bank);
      return result;
    }
    db.wait_idle();
  }
  result.patches = patch_count(ds);
  result.ok = ds != nullptr && db.error.empty();
  if (!ds && result.error.empty()) result.error = "the database did not add " + name;
  if (!db.error.empty()) result.error = db.error;
  return result;
}

}  // namespace pulp_importer_native_nodal
