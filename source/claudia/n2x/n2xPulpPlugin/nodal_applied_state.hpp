#pragma once

#include <array>
#include <optional>
#include <pulp/state/store.hpp>

namespace pulp_importer_native_nodal {

struct NodalIdentifiedValue {
  float value = 0;
  std::optional<pulp::state::ParameterFeedbackBaseline> baseline;
};

// One bounded attempt. A racing writer leaves the value usable for ordinary
// control dispatch but cannot grant lifecycle hydration authority.
inline NodalIdentifiedValue nodal_read_identified_value(
    pulp::state::StateStore& store, pulp::state::ParamID id) {
  const auto before = store.capture_feedback_baseline(id);
  const auto value = store.get_value(id);
  const auto after = store.capture_feedback_baseline(id);
  if (before && after && before->packed_identity() == after->packed_identity())
    return {value, after};
  return {value, std::nullopt};
}

// This is not a concurrent container. The worker owns its ledger under the
// device lock; the audio callback owns a separate publication ledger. Copy and
// merge only when the audio callback is quiesced and the worker barrier holds.
class NodalAppliedState final {
public:
  static constexpr std::size_t capacity = 256;
  static constexpr unsigned global = 4;
  using Baseline = pulp::state::ParameterFeedbackBaseline;

  explicit NodalAppliedState(uint64_t generation = 0) : generation_(generation) {}
  void reset(uint64_t generation) {
    generation_ = generation;
    for (auto& domain : applied_) domain.fill(std::nullopt);
  }
  void record(const Baseline& baseline, unsigned domain, uint64_t generation) {
    if (generation != generation_ || domain > global || !baseline.valid() ||
        baseline.id() >= capacity) return;
    applied_[domain][baseline.id()] = baseline;
  }
  // Retain only a genuine token recaptured after a successful conditional
  // publication. A concurrent edit cannot be mistaken for that publication.
  void record_publication(pulp::state::StateStore& store, pulp::state::ParamID id,
                          const pulp::state::ConditionalParameterApplyResult& result,
                          unsigned domain, uint64_t generation) {
    if (result.status != pulp::state::ConditionalParameterApplyStatus::Applied) return;
    const auto current = store.capture_feedback_baseline(id);
    if (current && current->packed_identity() == result.current_identity)
      record(*current, domain, generation);
  }
  std::optional<Baseline> current(pulp::state::StateStore& store,
                                  pulp::state::ParamID id, unsigned domain,
                                  uint64_t generation) const {
    if (generation != generation_ || domain > global || id >= capacity) return {};
    const auto& applied = applied_[domain][id];
    if (!applied) return {};
    const auto now = store.capture_feedback_baseline(id);
    if (!now || now->packed_identity() != applied->packed_identity()) return {};
    // Return the originally acknowledged opaque token, preserving its owner.
    return applied;
  }

private:
  uint64_t generation_ = 0;
  std::array<std::array<std::optional<Baseline>, capacity>, global + 1> applied_{};
};

} // namespace pulp_importer_native_nodal
