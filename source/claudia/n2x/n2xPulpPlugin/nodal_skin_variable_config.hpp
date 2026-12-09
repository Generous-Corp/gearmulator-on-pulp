#pragma once
#include "nodal_skin_variable_state.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace pulp_importer_native_nodal {
inline std::filesystem::path nodal_skin_config_path() {
  if (const char *path = std::getenv("PULP_NODAL_SKINVARS_PATH"); path && *path)
    return path;
  if (const char *home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) /
           "Library/Application Support/Pulp/Native Nodal Proof/skinvars.v1";
  return {};
}
inline std::optional<NodalSkinVariables::Values>
nodal_read_skin_config(const std::filesystem::path &path) {
  if (path.empty())
    return {};
  std::error_code error;
  const auto exists = std::filesystem::exists(path, error);
  if (error)
    return {};
  if (!exists)
    return NodalSkinVariables::Values{};
  const auto size = std::filesystem::file_size(path, error);
  if (error || size < 16 || size > nodal_max_skin_state)
    return {};
  std::ifstream input(path, std::ios::binary);
  std::vector<uint8_t> bytes(size);
  if (!input.read(reinterpret_cast<char *>(bytes.data()),
                  static_cast<std::streamsize>(size)))
    return {};
  if (input.peek() != std::char_traits<char>::eof())
    return {};
  return nodal_decode_skin_state(bytes);
}
// Merge a single changed key under a process-shared file lock, then replace the
// complete config atomically. Existing product maps deliberately do not reload.
inline bool
nodal_write_skin_config(const std::filesystem::path &path,
                        const std::string &name,
                        const std::optional<NodalSkinVariables::Value> &value) {
#if defined(__APPLE__) || defined(__linux__)
  if (path.empty())
    return false;
  std::error_code error;
  if (!path.parent_path().empty())
    std::filesystem::create_directories(path.parent_path(), error);
  if (error)
    return false;
  const auto lock_path = path.string() + ".lock";
  const int lock_fd = ::open(lock_path.c_str(),
                             O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (lock_fd < 0)
    return false;
  struct Lock {
    int fd;
    ~Lock() {
      ::flock(fd, LOCK_UN);
      ::close(fd);
    }
  } lock{lock_fd};
  if (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0)
    return false;
  auto values = nodal_read_skin_config(path);
  if (!values)
    return false; // Never overwrite a corrupt/unreadable config.
  if (value)
    values->insert_or_assign(name, *value);
  else
    values->erase(name);
  const auto encoded = nodal_encode_skin_state(*values, true);
  if (!encoded)
    return false;
  std::string temporary = path.string() + ".XXXXXX";
  const int fd = ::mkstemp(temporary.data());
  if (fd < 0)
    return false;
  size_t offset = 0;
  bool ok = true;
  while (offset < encoded->size()) {
    const auto written =
        ::write(fd, encoded->data() + offset, encoded->size() - offset);
    if (written <= 0) {
      ok = false;
      break;
    }
    offset += static_cast<size_t>(written);
  }
  if (ok)
    ok = ::fsync(fd) == 0;
  if (::close(fd) != 0)
    ok = false;
  if (ok) {
    std::filesystem::rename(temporary, path, error);
    ok = !error;
  }
  if (!ok)
    std::filesystem::remove(temporary, error);
  return ok;
#else
  return false; // Windows persistence needs its own lock/atomic replace proof.
#endif
}
inline bool nodal_configure_skin_variables(
    NodalSkinVariables &store,
    const std::filesystem::path &path = nodal_skin_config_path()) {
  auto values = nodal_read_skin_config(path);
  // Bind even on load failure so subsequent mutation cannot silently pretend
  // that a corrupt/unavailable config was saved successfully.
  store.configure_globals(
      values.value_or(NodalSkinVariables::Values{}),
      [path](const std::string &name,
             const std::optional<NodalSkinVariables::Value> &value) {
        return nodal_write_skin_config(path, name, value);
      });
  return values.has_value();
}
} // namespace pulp_importer_native_nodal
