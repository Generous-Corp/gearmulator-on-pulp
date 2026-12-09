#include "nodal_store_service.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

using namespace pulp_importer_native_nodal;
namespace {
[[noreturn]] void fail(const char* message) {
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}
void require(bool value, const char* message) { if (!value) fail(message); }

std::vector<uint8_t> program_dump(uint8_t sync) {
  n2x::State::SingleDump dump{};
  n2x::State::createDefaultSingle(dump, 0, n2x::SingleDumpBankA);
  n2x::State::changeSingleParameter(dump, n2x::Sync, sync);
  return {dump.begin(), dump.begin() + n2x::g_singleDumpSize};
}

NodalStoreMenuEntry add_command(const std::filesystem::path& path, uint8_t part) {
  NodalStoreMenuEntry command;
  command.operation = NodalStoreOperation::add;
  command.part = part;
  command.bank = path;
  return command;
}

std::vector<NodalStoreCompletion> wait_for(NodalStoreService& service) {
  for (int i = 0; i < 200; ++i) {
    auto done = service.drain_completions(8);
    if (!done.empty()) return done;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  fail("writer_completion_timeout");
}
} // namespace

int main() {
  const auto root = std::filesystem::temp_directory_path() / "nodal-store-service-test";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  const auto path = root / "LocalStorage" / "User Bank.syx";

  NodalStoreService service(root / "LocalStorage", 2);
  require(!service.enqueue(add_command(path, 2)).accepted, "unavailable_rejected");
  service.set_available(true);
  auto first = service.enqueue(add_command(path, 2));
  auto second = service.enqueue(add_command(path, 3));
  require(first.accepted && second.accepted, "enqueue_admitted");
  require(!service.enqueue(add_command(path, 0)).accepted, "queue_full_rejected");

  NodalStoreRequest request;
  require(service.try_take_request(request) && request.sequence == first.sequence,
          "worker_claimed_first");
  require(service.submit_snapshot(request.sequence, program_dump(1)),
          "snapshot_submitted");
  auto first_done = wait_for(service);
  require(first_done.size() == 1 &&
              first_done[0].state == NodalStoreCompletionState::completed &&
              first_done[0].command.part == 2 &&
              first_done[0].result.bank.entries.size() == 1 &&
              first_done[0].stored_entry.has_value() &&
              first_done[0].stored_entry->program == 0,
          "first_completion_and_result");

  require(service.try_take_request(request) && request.sequence == second.sequence,
          "worker_claimed_second");
  require(service.report_snapshot_failure(request.sequence, "rom_unavailable"),
          "snapshot_failure_reported");
  auto second_done = wait_for(service);
  require(second_done.size() == 1 &&
              second_done[0].state == NodalStoreCompletionState::failed &&
              second_done[0].error == "rom_unavailable" &&
              second_done[0].command.part == 3,
          "snapshot_failure_completion");

  auto another_request = service.enqueue(add_command(path, 2));
  require(another_request.accepted && service.try_take_request(request),
          "another_claimed");
  require(service.submit_snapshot(request.sequence, program_dump(2)), "another_submitted");
  const auto another_done = wait_for(service);
  require(another_done[0].stored_entry && another_done[0].stored_entry->program == 1,
          "another_entry_is_distinct");
  auto duplicate_request = service.enqueue(add_command(path, 2));
  require(duplicate_request.accepted && service.try_take_request(request),
          "duplicate_claimed");
  require(service.submit_snapshot(request.sequence, program_dump(1)),
          "duplicate_submitted");
  auto duplicate_done = wait_for(service);
  require(duplicate_done[0].state == NodalStoreCompletionState::completed &&
              duplicate_done[0].result.status == NodalLocalBankStatus::duplicate &&
              duplicate_done[0].stored_entry.has_value() &&
              duplicate_done[0].stored_entry->sysex ==
                  first_done[0].stored_entry->sysex,
          "duplicate_is_successful_noop");

  NodalStoreMenuEntry same_payload_overwrite;
  same_payload_overwrite.operation = NodalStoreOperation::overwrite;
  same_payload_overwrite.bank = path;
  same_payload_overwrite.expected_patch = NodalStorePatch{1, false, "Second",
      another_done[0].stored_entry->sysex};
  require(service.enqueue(same_payload_overwrite).accepted &&
              service.try_take_request(request), "same_payload_overwrite_claimed");
  require(service.submit_snapshot(request.sequence, program_dump(1)),
          "same_payload_overwrite_submitted");
  const auto overwritten = wait_for(service);
  require(overwritten[0].state == NodalStoreCompletionState::completed &&
              overwritten[0].stored_entry && overwritten[0].stored_entry->program == 1,
          "overwrite_preserves_selected_row_with_duplicate_payload");

  auto canceled = service.enqueue(add_command(path, 1));
  require(canceled.accepted && service.try_take_request(request),
          "inflight_claimed");
  service.set_available(false);
  auto canceled_done = service.drain_completions(1);
  require(canceled_done.size() == 1 &&
              canceled_done[0].error == "store_unavailable" &&
              !service.submit_snapshot(request.sequence, program_dump(4)),
          "inflight_cancelled_on_unavailable");
  service.set_available(true);
  auto pending = service.enqueue(add_command(path, 1));
  require(pending.accepted, "pending_admitted");
  service.set_available(false);
  auto pending_done = service.drain_completions(1);
  require(pending_done.size() == 1 && pending_done[0].error == "store_unavailable" &&
              !service.try_take_request(request), "pending_cancelled_on_unavailable");
  service.set_available(true);
  auto outside = add_command(root / "Imported" / "x.syx", 0);
  require(!service.enqueue(outside).accepted, "outside_bank_rejected");

  NodalStoreService stale(root / "LocalStorage", 2);
  stale.set_available(true);
  NodalStoreMenuEntry overwrite;
  overwrite.operation = NodalStoreOperation::overwrite;
  overwrite.part = 1;
  overwrite.bank = path;
  overwrite.performance = false;
  overwrite.expected_patch = NodalStorePatch{0, false, "stale", program_dump(99)};
  auto stale_request = stale.enqueue(overwrite);
  require(stale_request.accepted && stale.try_take_request(request), "stale_claimed");
  require(stale.submit_snapshot(request.sequence, program_dump(7)), "stale_submitted");
  auto stale_done = wait_for(stale);
  require(stale_done[0].state == NodalStoreCompletionState::failed &&
              stale_done[0].result.status == NodalLocalBankStatus::not_found,
          "stale_identity_rejected");

  NodalStoreService left(root / "Left" / "LocalStorage", 1);
  NodalStoreService right(root / "Right" / "LocalStorage", 1);
  left.set_available(true);
  right.set_available(true);
  NodalStoreMenuEntry left_create;
  left_create.operation = NodalStoreOperation::create_bank;
  left_create.part = 0;
  NodalStoreMenuEntry right_create;
  right_create.operation = NodalStoreOperation::create_bank;
  right_create.part = 1;
  const auto left_request = left.enqueue(left_create);
  const auto right_request = right.enqueue(right_create);
  require(left_request.accepted && right_request.accepted &&
              left_request.sequence == 1 && right_request.sequence == 1,
          "per_instance_sequences");
  require(left.try_take_request(request) && left.submit_snapshot(request.sequence, program_dump(2)),
          "left_isolated");
  require(right.try_take_request(request) && right.submit_snapshot(request.sequence, program_dump(3)),
          "right_isolated");
  require(wait_for(left)[0].result.bank.path != wait_for(right)[0].result.bank.path,
          "instance_paths_isolated");

  { NodalStoreService teardown(root / "Teardown" / "LocalStorage", 1); }
  std::filesystem::remove_all(root, ec);
  std::puts("native Nodal Store service: PASS");
}
