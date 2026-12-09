#pragma once
#include <array>
#include <atomic>
#include <cstdint>

namespace pulp_importer_native_nodal {
// Observer-only cumulative diagnostics. Relaxed counters are not a coherent
// transaction snapshot and must never control admission or DSP behavior.
struct NodalControlAuditSnapshot {
  std::array<uint64_t, 128> cc{};
  uint64_t ring = 0;
  uint64_t rejected_submissions = 0;
};
class NodalControlAuditAccess {
public:
  virtual ~NodalControlAuditAccess() = default;
  virtual NodalControlAuditSnapshot
  nodal_control_audit_snapshot() const noexcept = 0;
};
class NodalControlAuditCounters {
public:
  void processed(uint8_t cc, bool ring) noexcept {
    if (cc < cc_.size())
      cc_[cc].fetch_add(1, std::memory_order_relaxed);
    if (ring)
      ring_.fetch_add(1, std::memory_order_relaxed);
  }
  void rejected() noexcept {
    rejected_.fetch_add(1, std::memory_order_relaxed);
  }
  NodalControlAuditSnapshot snapshot() const noexcept {
    NodalControlAuditSnapshot result;
    for (std::size_t i = 0; i < cc_.size(); ++i)
      result.cc[i] = cc_[i].load(std::memory_order_relaxed);
    result.ring = ring_.load(std::memory_order_relaxed);
    result.rejected_submissions = rejected_.load(std::memory_order_relaxed);
    return result;
  }

private:
  std::array<std::atomic<uint64_t>, 128> cc_{};
  std::atomic<uint64_t> ring_{0}, rejected_{0};
};
} // namespace pulp_importer_native_nodal
