#pragma once

#include <array>
#include <optional>
#include <pulp/state/store.hpp>

namespace pulp_importer_native_nodal {

// Definition-time identities distinguish untouched UI defaults from host
// writes, including silent restore and explicit same-value publication.
class NodalBootstrapState final {
public:
  static constexpr std::size_t capacity = 256;
  void capture(pulp::state::StateStore &store, pulp::state::ParamID id) {
    if (id < capacity)
      baselines_[id] = store.capture_feedback_baseline(id);
  }
  void clear() { baselines_.fill(std::nullopt); }
  void retain(const pulp::state::ParameterFeedbackBaseline& baseline) {
    if (baseline.valid() && baseline.id() < capacity) baselines_[baseline.id()] = baseline;
  }
  bool hydrate(pulp::state::StateStore &store, pulp::state::ParamID id,
               float value) const {
    return apply(store, id, value).status ==
           pulp::state::ConditionalParameterApplyStatus::Applied;
  }
  pulp::state::ConditionalParameterApplyResult apply(
      pulp::state::StateStore &store, pulp::state::ParamID id, float value) const {
    if (id >= capacity || !baselines_[id])
      return {};
    return store.set_value_rt_if_baseline(*baselines_[id], value);
  }

private:
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>, capacity>
      baselines_{};
};

} // namespace pulp_importer_native_nodal
