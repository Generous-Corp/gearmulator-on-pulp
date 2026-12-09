#include "nodal_local_bank_store.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>

#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace pulp_importer_native_nodal {
namespace {

std::mutex g_local_bank_mutex;

class LocalBankFileLock final {
public:
  explicit LocalBankFileLock(const std::filesystem::path& bank)
      : path_(bank.string() + ".lock") {
#if defined(__APPLE__) || defined(__linux__)
    for (int attempt = 0; attempt < 500; ++attempt) {
      fd_ = ::open(path_.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
      if (fd_ < 0) return;
      if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) {
        owns_ = true;
        return;
      }
      ::close(fd_);
      fd_ = -1;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#else
    // Non-POSIX builds fail closed if a directory lock remains after a crash.
    // A platform helper can replace this with the native advisory primitive.
    std::error_code error;
    for (int attempt = 0; attempt < 500; ++attempt) {
      error.clear();
      if (std::filesystem::create_directory(path_, error)) {
        owns_ = true;
        return;
      }
      if (error && error != std::errc::file_exists) return;
      // No age-based stealing: a suspended live process can hold a lock for
      // longer than any timeout. Non-POSIX builds fail closed until a native
      // advisory-lock helper is supplied.
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#endif
  }
  ~LocalBankFileLock() {
#if defined(__APPLE__) || defined(__linux__)
    if (fd_ >= 0) ::close(fd_);
#else
    if (owns_) {
      std::error_code error;
      std::filesystem::remove(path_, error);
    }
#endif
  }
  bool owns() const { return owns_; }

private:
  std::filesystem::path path_;
#if defined(__APPLE__) || defined(__linux__)
  int fd_ = -1;
#endif
  bool owns_ = false;
};

bool is_local_storage_path(const std::filesystem::path& path) {
  if (path.parent_path().filename() != "LocalStorage") return false;
  // A caller cannot turn an imported path into LocalStorage by spelling
  // `LocalStorage/../Imported`. Reject traversal and symlink components before
  // touching the path; the reserved directory itself is created by us.
  for (const auto& component : path) {
    if (component == "..") return false;
  }
  std::error_code error;
  std::filesystem::path walked;
  for (const auto& component : path) {
    walked /= component;
    error.clear();
    const auto status = std::filesystem::symlink_status(walked, error);
    if (error || !std::filesystem::is_symlink(status)) continue;
    // macOS exposes /var and /tmp as stable system aliases. They do not
    // change the caller-selected LocalStorage directory. Any user-created
    // ancestor alias is rejected to prevent escaping the reserved root.
    const auto text = walked.generic_string();
    if (text != "/var" && text != "/tmp" && text != "/private") return false;
  }
  error.clear();
  const auto parent_status = std::filesystem::symlink_status(path.parent_path(), error);
  if (!error && std::filesystem::is_symlink(parent_status)) return false;
  error.clear();
  const auto target_status = std::filesystem::symlink_status(path, error);
  if (!error && std::filesystem::is_symlink(target_status)) return false;
  return true;
}

bool same_patch_payload(const std::vector<uint8_t>& left,
                        const std::vector<uint8_t>& right) {
  if (!nodal_valid_preset_dump(left) || !nodal_valid_preset_dump(right)) return false;
  if (left.size() <= n2x::g_sysexContainerSize ||
      right.size() <= n2x::g_sysexContainerSize)
    return false;
  // Patch::setHashFromMessages strips each message's header and footer. Nodal
  // banks contain one message per entry, so compare that canonical payload.
  const auto left_begin = left.begin() + n2x::g_sysexHeaderSize;
  const auto right_begin = right.begin() + n2x::g_sysexHeaderSize;
  const auto left_end = left.end() - n2x::g_sysexFooterSize;
  const auto right_end = right.end() - n2x::g_sysexFooterSize;
  return std::vector<uint8_t>(left_begin, left_end) ==
         std::vector<uint8_t>(right_begin, right_end);
}

NodalLocalBankEntry make_entry(std::vector<uint8_t> sysex) {
  NodalLocalBankEntry entry;
  entry.performance = n2x::State::isMultiDump(sysex);
  entry.program = sysex[n2x::IdxMsgSpec];
  entry.sysex = std::move(sysex);
  return entry;
}

bool read_file(const std::filesystem::path& path, std::vector<uint8_t>& bytes,
               bool& exists) {
  std::error_code error;
  exists = std::filesystem::exists(path, error);
  if (error || !exists) return !error;
  if (!std::filesystem::is_regular_file(path, error) || error) return false;
  const auto size = std::filesystem::file_size(path, error);
  if (error || size == 0 || size > 64 * 1024 * 1024) return false;
  std::ifstream input(path, std::ios::binary);
  if (!input) return false;
  bytes.resize(static_cast<std::size_t>(size));
  return static_cast<bool>(input.read(reinterpret_cast<char*>(bytes.data()),
                                      static_cast<std::streamsize>(bytes.size())));
}

NodalLocalBankResult read_impl(const std::filesystem::path& path) {
  NodalLocalBankResult result;
  result.bank.path = path;
  if (!is_local_storage_path(path)) {
    result.status = NodalLocalBankStatus::invalid;
    return result;
  }
  std::vector<uint8_t> bytes;
  bool exists = false;
  if (!read_file(path, bytes, exists)) {
    result.status = NodalLocalBankStatus::io_error;
    return result;
  }
  if (!exists) {
    result.status = NodalLocalBankStatus::ok;
    return result;
  }
  const auto messages = nodal_extract_local_bank_messages(bytes);
  if (messages.empty()) {
    result.status = NodalLocalBankStatus::malformed_bank;
    return result;
  }
  // A local bank must be entirely valid. Silently dropping one malformed
  // frame would make an overwrite destructive, so fail closed instead.
  for (const auto& message : messages) {
    if (!nodal_valid_preset_dump(message)) {
      result.status = NodalLocalBankStatus::malformed_bank;
      return result;
    }
    result.bank.entries.push_back(make_entry(message));
  }
  result.status = NodalLocalBankStatus::ok;
  return result;
}

std::filesystem::path temporary_path(const std::filesystem::path& path) {
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
#if defined(__APPLE__) || defined(__linux__)
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ull;
#endif
  return path.string() + ".tmp." + std::to_string(pid) + "." +
         std::to_string(static_cast<unsigned long long>(ticks));
}

NodalLocalBankResult write_bank(NodalLocalBank bank, NodalLocalBankStatus status) {
  NodalLocalBankResult result;
  result.bank = bank;
  if (!is_local_storage_path(bank.path)) {
    result.status = NodalLocalBankStatus::invalid;
    return result;
  }
  std::error_code error;
  if (!bank.path.parent_path().empty())
    std::filesystem::create_directories(bank.path.parent_path(), error);
  if (error) {
    result.status = NodalLocalBankStatus::io_error;
    return result;
  }

  const auto temporary = temporary_path(bank.path);
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
      result.status = NodalLocalBankStatus::io_error;
      return result;
    }
    for (const auto& entry : bank.entries) {
      if (!nodal_valid_preset_dump(entry.sysex)) {
        output.close();
        std::filesystem::remove(temporary, error);
        result.status = NodalLocalBankStatus::invalid;
        return result;
      }
      output.write(reinterpret_cast<const char*>(entry.sysex.data()),
                   static_cast<std::streamsize>(entry.sysex.size()));
    }
    output.flush();
    if (!output) {
      output.close();
      std::filesystem::remove(temporary, error);
      result.status = NodalLocalBankStatus::io_error;
      return result;
    }
  }
  std::filesystem::rename(temporary, bank.path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    result.status = NodalLocalBankStatus::io_error;
    return result;
  }
  result.status = status;
  return result;
}

NodalLocalBankResult mutate_add(const std::filesystem::path& path,
                                std::vector<uint8_t> sysex, bool performance) {
  if (!nodal_valid_preset_dump(sysex) || n2x::State::isMultiDump(sysex) != performance)
    return {NodalLocalBankStatus::invalid, {path, {}}};
  if (!is_local_storage_path(path))
    return {NodalLocalBankStatus::invalid, {path, {}}};
  std::error_code parent_error;
  std::filesystem::create_directories(path.parent_path(), parent_error);
  if (parent_error)
    return {NodalLocalBankStatus::io_error, {path, {}}};
  LocalBankFileLock file_lock(path);
  if (!file_lock.owns()) return {NodalLocalBankStatus::io_error, {path, {}}};
  auto existing = read_impl(path);
  if (existing.status != NodalLocalBankStatus::ok) return existing;
  const uint8_t incoming_program = sysex[n2x::IdxMsgSpec];
  for (const auto& entry : existing.bank.entries) {
    if (entry.performance == performance && entry.program == incoming_program &&
        same_patch_payload(entry.sysex, sysex)) {
      existing.status = NodalLocalBankStatus::duplicate;
      return existing;
    }
  }
  uint32_t max_program = 0;
  for (const auto& entry : existing.bank.entries)
    max_program = std::max(max_program, static_cast<uint32_t>(entry.program));
  if (!existing.bank.entries.empty() && max_program >= n2x::g_programsPerBank)
    return {NodalLocalBankStatus::invalid, existing.bank};
  const auto assigned = existing.bank.entries.empty() ? uint8_t{0} :
      static_cast<uint8_t>(max_program + 1);
  if (!nodal_set_local_patch_location(sysex, performance, assigned))
    return {NodalLocalBankStatus::invalid, existing.bank};
  existing.bank.entries.push_back(make_entry(std::move(sysex)));
  std::sort(existing.bank.entries.begin(), existing.bank.entries.end(),
            [](const auto& a, const auto& b) { return a.program < b.program; });
  return write_bank(std::move(existing.bank), NodalLocalBankStatus::added);
}

NodalLocalBankResult mutate_replace(const std::filesystem::path& path,
                                    const NodalLocalPatchIdentity& identity,
                                    std::vector<uint8_t> sysex, bool performance) {
  // Gearmulator's Patch::replaceData replaces payload/name/hash while keeping
  // the selected LocalStorage row identity. The Save menu offers both Program
  // and Performance replacements for that row, so the incoming dump kind may
  // differ from identity.performance.
  if (!nodal_valid_preset_dump(sysex) ||
      n2x::State::isMultiDump(sysex) != performance)
    return {NodalLocalBankStatus::invalid, {path, {}}};
  if (!is_local_storage_path(path))
    return {NodalLocalBankStatus::invalid, {path, {}}};
  std::error_code parent_error;
  std::filesystem::create_directories(path.parent_path(), parent_error);
  if (parent_error)
    return {NodalLocalBankStatus::io_error, {path, {}}};
  LocalBankFileLock file_lock(path);
  if (!file_lock.owns()) return {NodalLocalBankStatus::io_error, {path, {}}};
  auto existing = read_impl(path);
  if (existing.status != NodalLocalBankStatus::ok) return existing;
  const auto it = std::find_if(existing.bank.entries.begin(), existing.bank.entries.end(),
      [&](const auto& entry) {
        return entry.performance == identity.performance &&
               entry.program == identity.program &&
               same_patch_payload(entry.sysex, identity.sysex);
      });
  if (it == existing.bank.entries.end()) {
    existing.status = NodalLocalBankStatus::not_found;
    return existing;
  }
  const auto incoming_performance = n2x::State::isMultiDump(sysex);
  if (!nodal_set_local_patch_location(sysex, incoming_performance, identity.program))
    return {NodalLocalBankStatus::invalid, existing.bank};
  it->sysex = std::move(sysex);
  it->performance = incoming_performance;
  it->program = identity.program;
  return write_bank(std::move(existing.bank), NodalLocalBankStatus::replaced);
}

} // namespace

NodalLocalBankResult nodal_read_local_bank(const std::filesystem::path& path) {
  return read_impl(path);
}

bool nodal_set_local_patch_location(std::vector<uint8_t>& sysex,
                                    bool performance, uint8_t program) {
  if (!nodal_valid_preset_dump(sysex) ||
      n2x::State::isMultiDump(sysex) != performance ||
      program > n2x::g_programsPerBank)
    return false;
  sysex[n2x::IdxMsgType] = performance ? n2x::MultiDumpBankA : n2x::SingleDumpBankA;
  sysex[n2x::IdxMsgSpec] = program;
  return true;
}

NodalLocalBankResult nodal_add_local_patch(const std::filesystem::path& path,
                                           std::vector<uint8_t> sysex,
                                           bool performance) {
  std::scoped_lock lock(g_local_bank_mutex);
  return mutate_add(path, std::move(sysex), performance);
}

NodalLocalBankResult nodal_replace_local_patch(const std::filesystem::path& path,
                                               const NodalLocalPatchIdentity& identity,
                                               std::vector<uint8_t> sysex,
                                               bool performance) {
  std::scoped_lock lock(g_local_bank_mutex);
  return mutate_replace(path, identity, std::move(sysex), performance);
}

} // namespace pulp_importer_native_nodal
