#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

namespace pulp_importer_native_nodal {

// Bounded physical-input admission, not a generic MIDI completeness contract.
// 1024 matches Nodal's worker mailbox and covers its 725-byte named multi dump.
// Owners keep this object alive outside the audio callback. OS callbacks may
// capture shared ownership; audio consumers must not take/release that owner.
class NodalPhysicalSysex final {
 public:
  static constexpr std::size_t kCapacity = 16;
  static constexpr std::size_t kMaxBytes = 1024;
  static_assert(std::atomic<uint32_t>::is_always_lock_free);
  static_assert(std::atomic<uint64_t>::is_always_lock_free);

  enum class Origin { Physical };
  struct PacketView {
    Origin origin = Origin::Physical;
    std::span<const uint8_t> bytes;
    double timestamp;
  };

  struct Counters {
    uint64_t invalid, full, contention, stale, destination;
  };

  // Called under the owner's lifecycle mutex, never by the audio callback.
  // Zero disables admission permanently on identity exhaustion (no ABA wrap).
  uint64_t next_connection() noexcept {
    const auto current = generation_.load(std::memory_order_relaxed);
    const auto next = current == 0 || current == std::numeric_limits<uint64_t>::max()
                          ? 0 : current + 1;
    generation_.store(next, std::memory_order_release);
    return next;
  }

  void receive(uint64_t connection, std::span<const uint8_t> bytes, double timestamp) noexcept {
    if (connection == 0 || connection != generation_.load(std::memory_order_acquire)) {
      stale_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    // Complete SysEx7 only: embedded status/realtime and SysEx8 bytes are
    // rejected. Backend reassembly must remove interleaved realtime first.
    if (bytes.size() < 2 || bytes.size() > kMaxBytes ||
        bytes.front() != 0xf0 || bytes.back() != 0xf7 ||
        std::any_of(bytes.begin() + 1, bytes.end() - 1, [](uint8_t byte) { return byte >= 0x80; })) {
      invalid_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    // Backends need not promise serialized callback delivery. Serialize only
    // producers with a nonblocking try-entry; the audio consumer never waits.
    if (producer_.test_and_set(std::memory_order_acquire)) {
      contention_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    const auto head = head_.load(std::memory_order_relaxed);
    const auto tail = tail_.load(std::memory_order_acquire);
    if (head - tail < kCapacity) {
      auto& packet = packets_[head % kCapacity];
      packet.generation = connection;
      packet.size = static_cast<uint16_t>(bytes.size());
      packet.timestamp = timestamp;
      std::copy(bytes.begin(), bytes.end(), packet.bytes.begin());
      head_.store(head + 1, std::memory_order_release);
    } else {
      full_.fetch_add(1, std::memory_order_relaxed);
    }
    producer_.clear(std::memory_order_release);
  }

  // One audio consumer. The typed sink must synchronously copy the borrowed
  // bytes into its reserved storage, preserve Physical origin, and return
  // false on capacity exhaustion. It may not retain PacketView or allocate.
  // Invalidation does not reset indices. Previously admitted block events
  // remain owned by the block across a concurrent disconnect.
  template<class Sink>
  void drain(Sink&& sink) noexcept {
    static_assert(std::is_nothrow_invocable_r_v<bool, Sink&, PacketView>);
    auto tail = tail_.load(std::memory_order_relaxed);
    const auto head = head_.load(std::memory_order_acquire);
    while (tail != head) {
      const auto& packet = packets_[tail % kCapacity];
      if (packet.generation != generation_.load(std::memory_order_acquire)) {
        stale_.fetch_add(1, std::memory_order_relaxed);
      } else if (!sink(PacketView{Origin::Physical,
                                 {packet.bytes.data(), packet.size}, packet.timestamp})) {
        destination_.fetch_add(1, std::memory_order_relaxed);
      }
      // The producer cannot reuse these bytes until the sink owns its copy.
      tail_.store(++tail, std::memory_order_release);
    }
  }

  Counters counters() const noexcept {
    return {invalid_.load(std::memory_order_relaxed), full_.load(std::memory_order_relaxed),
            contention_.load(std::memory_order_relaxed), stale_.load(std::memory_order_relaxed),
            destination_.load(std::memory_order_relaxed)};
  }

 private:
  struct Packet {
    std::array<uint8_t, kMaxBytes> bytes{};
    uint64_t generation = 0;
    double timestamp = 0;
    uint16_t size = 0;
  };
  std::array<Packet, kCapacity> packets_{};
  std::atomic<uint64_t> generation_{1};
  std::atomic<uint32_t> head_{0}, tail_{0};
  std::atomic_flag producer_ = ATOMIC_FLAG_INIT;
  std::atomic<uint64_t> invalid_{0}, full_{0}, contention_{0}, stale_{0}, destination_{0};
};

}  // namespace pulp_importer_native_nodal
