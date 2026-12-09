#include "nodal_local_bank_store.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <atomic>
#include <string_view>
#include <thread>

#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

using namespace pulp_importer_native_nodal;

static int check(bool value, const char* message) {
  if (!value) std::cerr << "FAIL: " << message << '\n';
  return value ? 0 : 1;
}

static std::string shell_quote(std::string_view value) {
  std::string result{"'"};
  for (const char ch : value) {
    if (ch == '\'') result += "'\\''";
    else result += ch;
  }
  result += '\'';
  return result;
}

static std::vector<uint8_t> single_dump(uint8_t sync) {
  n2x::State::SingleDump dump{};
  n2x::State::createDefaultSingle(dump, 0, n2x::SingleDumpBankA);
  n2x::State::changeSingleParameter(dump, n2x::Sync, sync);
  return {dump.begin(), dump.begin() + n2x::g_singleDumpSize};
}

static std::vector<uint8_t> performance_dump(uint8_t detune) {
  n2x::State::MultiDump dump{};
  n2x::State::createDefaultMulti(dump, n2x::MultiDumpBankA);
  n2x::State::setMultiParam(dump, n2x::MultiParam::UnisonDetune, 0, detune);
  return {dump.begin(), dump.begin() + n2x::g_multiDumpSize};
}

int main(int argc, char** argv) {
  if ((argc == 4 || argc == 5) && std::string_view(argv[1]) == "--add-child") {
    const auto path = std::filesystem::path(argv[2]);
    const auto sync = static_cast<uint8_t>(std::stoi(argv[3]));
    if (argc == 5) {
      std::ofstream ready(argv[4]);
      ready << "ready\n";
    }
    return nodal_add_local_patch(path, single_dump(sync), false).status ==
                   NodalLocalBankStatus::added
               ? 0
               : 1;
  }
  const auto root = std::filesystem::temp_directory_path() /
                    "nodal-local-bank-store-focused-test";
  std::error_code error;
  std::filesystem::remove_all(root, error);
  const auto bank_path = root / "LocalStorage" / "User Bank.syx";
  const auto imported_path = root / "Imported.syx";

  const auto program = single_dump(3);
  const auto performance = performance_dump(37);
  if (check(program.size() == 139 && performance.size() == 715,
            "source-generated N2X dump sizes changed")) return 1;
  if (check(nodal_read_local_bank(imported_path).status == NodalLocalBankStatus::invalid,
            "imported path was accepted as LocalStorage")) return 1;
  const auto traversal_path = root / "LocalStorage" / ".." / "Imported.syx";
  if (check(nodal_read_local_bank(traversal_path).status == NodalLocalBankStatus::invalid,
            "traversal path escaped LocalStorage reservation")) return 1;
  const auto alias = root / "Alias";
  std::filesystem::create_symlink(root, alias, error);
  if (!error) {
    const auto escaped = alias / "LocalStorage" / "Escaped.syx";
    if (check(nodal_read_local_bank(escaped).status == NodalLocalBankStatus::invalid,
              "ancestor symlink escaped LocalStorage reservation")) return 1;
  }

  auto added = nodal_add_local_patch(bank_path, program, false);
  if (check(added.status == NodalLocalBankStatus::added && added.bank.entries.size() == 1,
            "first Program was not added")) return 1;
  if (check(added.bank.entries.front().program == 0 &&
                added.bank.entries.front().sysex[n2x::IdxMsgSpec] == 0,
            "first Program did not retain slot zero")) return 1;
  if (check(std::filesystem::is_regular_file(bank_path),
            "first Program bank was not committed")) return 1;

  const auto malformed_path = root / "LocalStorage" / "Malformed.syx";
  {
    std::ofstream output(malformed_path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(program.data()),
                 static_cast<std::streamsize>(program.size() - 1));
  }
  if (check(nodal_read_local_bank(malformed_path).status ==
                NodalLocalBankStatus::malformed_bank,
            "truncated local bank was accepted")) return 1;
  {
    std::ofstream output(malformed_path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(program.data()),
                 static_cast<std::streamsize>(program.size()));
    const uint8_t garbage = 0x01;
    output.write(reinterpret_cast<const char*>(&garbage), 1);
  }
  if (check(nodal_read_local_bank(malformed_path).status ==
                NodalLocalBankStatus::malformed_bank,
            "garbage after local bank was accepted")) return 1;

  added = nodal_add_local_patch(bank_path, performance, true);
  if (check(added.status == NodalLocalBankStatus::added && added.bank.entries.size() == 2,
            "mixed Performance was not added")) return 1;
  if (check(added.bank.entries[1].program == 1 &&
                added.bank.entries[1].sysex[n2x::IdxMsgSpec] == 1,
            "mixed bank did not follow PatchManager global numbering")) return 1;

  auto duplicate = nodal_add_local_patch(bank_path, program, false);
  if (check(duplicate.status == NodalLocalBankStatus::duplicate &&
                duplicate.bank.entries.size() == 2,
            "same source/program/hash was duplicated")) return 1;

  auto second_program = single_dump(5);
  added = nodal_add_local_patch(bank_path, second_program, false);
  if (check(added.status == NodalLocalBankStatus::added && added.bank.entries.size() == 3,
            "distinct Program was not added")) return 1;
  if (check(added.bank.entries.back().program == 2,
            "distinct Program did not receive next global slot")) return 1;

  auto replacement = single_dump(9);
  NodalLocalPatchIdentity identity{false, 0, program};
  auto replaced = nodal_replace_local_patch(bank_path, identity, replacement, false);
  if (check(replaced.status == NodalLocalBankStatus::replaced &&
                replaced.bank.entries.size() == 3,
            "exact LocalStorage patch was not replaced")) return 1;
  if (check(replaced.bank.entries.front().program == 0 &&
                n2x::State::getSingleParam(replaced.bank.entries.front().sysex,
                                           n2x::Sync, 0) !=
                    n2x::State::getSingleParam(program, n2x::Sync, 0),
            "replacement changed the wrong slot or payload")) return 1;

  auto missing = nodal_replace_local_patch(bank_path,
      NodalLocalPatchIdentity{false, 0, single_dump(99)}, single_dump(11), false);
  if (check(missing.status == NodalLocalBankStatus::not_found &&
                missing.bank.entries.size() == 3,
            "non-matching overwrite was accepted")) return 1;
  auto cross_kind = nodal_replace_local_patch(bank_path,
      NodalLocalPatchIdentity{false, 0, replaced.bank.entries.front().sysex},
      performance, true);
  if (check(cross_kind.status == NodalLocalBankStatus::replaced &&
                cross_kind.bank.entries.front().performance,
            "cross-kind overwrite did not match original replaceData semantics")) return 1;

  const auto before_failure = [&] {
    std::ifstream input(bank_path, std::ios::binary);
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>()};
  }();
  // A directory at the destination forces the final rename to fail. The
  // existing bank must remain unchanged and the temporary must be cleaned.
  const auto blocked = root / "LocalStorage" / "Blocked.syx";
  std::filesystem::create_directories(blocked, error);
  auto failure = nodal_add_local_patch(blocked, single_dump(13), false);
  if (check(failure.status == NodalLocalBankStatus::io_error,
            "failed atomic destination was reported as success")) return 1;
  if (check(std::filesystem::is_directory(blocked),
            "failed atomic write replaced the original destination")) return 1;
  for (const auto& entry : std::filesystem::directory_iterator(root / "LocalStorage")) {
    if (entry.path().filename().string().find("Blocked.syx.tmp.") == 0)
      return check(false, "failed atomic write left a temporary file");
  }

  const auto nested_local_path = root / "LocalStorage" / "Nested" / "Imported.syx";
  std::filesystem::create_directories(nested_local_path.parent_path(), error);
  std::ofstream nested_local(nested_local_path, std::ios::binary);
  nested_local.write(reinterpret_cast<const char*>(program.data()),
                     static_cast<std::streamsize>(program.size()));
  nested_local.close();
  const auto rescanned = nodal_scan_presets(root);
  if (check(rescanned.size() == 4, "nested LocalStorage file was not cataloged")) return 1;
  if (check(std::count_if(rescanned.begin(), rescanned.end(), [](const auto& p) {
                return p.source_kind == NodalPreset::SourceKind::LocalStorage &&
                       p.local_bank_path.filename() == "User Bank.syx";
              }) == 3,
            "local bank entries were not marked LocalStorage")) return 1;
  const auto nested_preset = std::find_if(rescanned.begin(), rescanned.end(),
      [&](const auto& p) { return p.path == nested_local_path; });
  if (check(nested_preset != rescanned.end() &&
                nested_preset->source_kind == NodalPreset::SourceKind::ImportedFile &&
                nested_preset->local_bank_path.empty(),
            "nested LocalStorage file was incorrectly offered for overwrite")) return 1;
  if (check(before_failure.size() == std::filesystem::file_size(bank_path),
            "bank size changed while testing failure isolation")) return 1;
  std::ifstream after_failure_input(bank_path, std::ios::binary);
  const std::vector<uint8_t> after_failure{
      std::istreambuf_iterator<char>(after_failure_input),
      std::istreambuf_iterator<char>()};
  if (check(after_failure == before_failure,
            "failed atomic write changed an existing bank")) return 1;

  const auto concurrent_path = root / "LocalStorage" / "Concurrent.syx";
  std::array<NodalLocalBankStatus, 8> concurrent_status{};
  std::array<std::thread, 8> workers;
  for (std::size_t i = 0; i < workers.size(); ++i) {
    workers[i] = std::thread([&, i] {
      concurrent_status[i] = nodal_add_local_patch(
          concurrent_path, single_dump(static_cast<uint8_t>(20 + i)), false).status;
    });
  }
  for (auto& worker : workers) worker.join();
  const auto concurrent = nodal_read_local_bank(concurrent_path);
  if (check(concurrent.bank.entries.size() == 8,
            "concurrent adds lost a bank update")) return 1;
  if (check(std::all_of(concurrent_status.begin(), concurrent_status.end(),
                        [](auto status) { return status == NodalLocalBankStatus::added; }),
            "concurrent add did not serialize successfully")) return 1;
  for (std::size_t i = 0; i < concurrent.bank.entries.size(); ++i)
    if (concurrent.bank.entries[i].program != i)
      return check(false, "concurrent add assigned a non-consecutive slot");

  // Exercise the filesystem lock across independent processes. The in-process
  // mutex above cannot catch two plugin instances writing the same bank.
  const auto process_path = root / "LocalStorage" / "CrossProcess.syx";
  std::array<int, 8> process_status{};
  std::array<std::thread, 8> process_workers;
  for (std::size_t i = 0; i < process_workers.size(); ++i) {
    process_workers[i] = std::thread([&, i] {
      const std::string command = shell_quote(argv[0]) + " --add-child " +
          shell_quote(process_path.string()) + " " + std::to_string(40 + i) +
          " >/dev/null 2>&1";
      process_status[i] = std::system(command.c_str());
    });
  }
  for (auto& worker : process_workers) worker.join();
  const auto process_bank = nodal_read_local_bank(process_path);
  if (check(process_bank.bank.entries.size() == 8,
            "cross-process adds lost a bank update")) return 1;
  if (check(std::all_of(process_status.begin(), process_status.end(),
                        [](int status) { return status == 0; }),
            "cross-process add did not serialize successfully")) return 1;

  // An old lock-file timestamp must not be treated as proof that a holder
  // died. Advisory flock ignores stale metadata and remains fail-closed.
  const auto stale_path = root / "LocalStorage" / "StaleMetadata.syx";
  const auto stale_lock = std::filesystem::path(stale_path.string() + ".lock");
  { std::ofstream lock_file(stale_lock); }
  std::filesystem::last_write_time(
      stale_lock, std::filesystem::file_time_type::clock::now() -
          std::chrono::hours(1), error);
  const auto stale_result = nodal_add_local_patch(stale_path, single_dump(77), false);
  if (check(stale_result.status == NodalLocalBankStatus::added,
            "stale lock metadata blocked a safe advisory-lock acquisition")) return 1;

#if defined(__APPLE__) || defined(__linux__)
  // Hold an old-dated flock in this process while an independent child tries
  // to mutate the same bank. The child must remain blocked and must not create
  // the destination until the live holder releases the lock.
  const auto live_path = root / "LocalStorage" / "LiveHolder.syx";
  const auto live_lock = std::filesystem::path(live_path.string() + ".lock");
  const auto live_ready = root / "child.ready";
  const int live_fd = ::open(live_lock.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (check(live_fd >= 0 && ::flock(live_fd, LOCK_EX | LOCK_NB) == 0,
            "could not establish live advisory lock holder")) return 1;
  std::filesystem::last_write_time(
      live_lock, std::filesystem::file_time_type::clock::now() -
          std::chrono::hours(1), error);
  std::atomic<bool> child_started{false};
  int live_child_status = -1;
  std::thread live_child([&] {
    child_started.store(true, std::memory_order_release);
    const std::string command = shell_quote(argv[0]) + " --add-child " +
        shell_quote(live_path.string()) + " 88 " + shell_quote(live_ready.string()) +
        " >/dev/null 2>&1";
    live_child_status = std::system(command.c_str());
  });
  while (!child_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  for (int attempt = 0; attempt < 200 && !std::filesystem::exists(live_ready); ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (check(std::filesystem::exists(live_ready),
            "live-lock child did not reach mutation readiness")) {
    ::flock(live_fd, LOCK_UN);
    ::close(live_fd);
    live_child.join();
    return 1;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  if (check(!std::filesystem::exists(live_path),
            "live flock holder was incorrectly stolen by child mutation")) {
    ::flock(live_fd, LOCK_UN);
    ::close(live_fd);
    live_child.join();
    return 1;
  }
  ::flock(live_fd, LOCK_UN);
  ::close(live_fd);
  live_child.join();
  if (check(live_child_status == 0 &&
                nodal_read_local_bank(live_path).bank.entries.size() == 1,
            "child mutation did not proceed after live flock release")) return 1;
#endif

  const auto symlink_path = root / "LocalStorage" / "Escaped.syx";
  std::filesystem::create_symlink(imported_path, symlink_path, error);
  if (!error && check(nodal_read_local_bank(symlink_path).status ==
                          NodalLocalBankStatus::invalid,
                      "symlink path escaped LocalStorage reservation")) return 1;

  std::filesystem::remove_all(root, error);
  return 0;
}
