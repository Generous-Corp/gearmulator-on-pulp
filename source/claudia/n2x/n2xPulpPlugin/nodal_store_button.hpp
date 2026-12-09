#pragma once

#include "nodal_store_menu.hpp"
#include <pulp/view/view.hpp>
#include <pulp/view/frame_clock.hpp>
#include <functional>

namespace pulp_importer_native_nodal {

// View callbacks own their session state; an open menu never retains a raw
// processor or button pointer. The service reports admission/storage failures
// separately from the momentary pressed artwork.
class NodalStoreButton final : public pulp::view::View {
public:
  using Menu = std::vector<NodalStoreMenuEntry>;
  NodalStoreButton(std::function<Menu()> menu,
                   std::function<void(NodalStoreMenuEntry)> submit,
                   std::function<std::string()> poll);
  ~NodalStoreButton() override;
  void on_frame_clock_changed() override;
  bool wants_mouse_input() const override { return true; }
  void on_mouse_down(pulp::view::Point) override;
  void on_mouse_up(pulp::view::Point) override;
  void paint(pulp::canvas::Canvas&) override;
private:
  std::function<Menu()> menu_;
  std::function<void(NodalStoreMenuEntry)> submit_;
  std::function<std::string()> poll_;
  void detach_clock();
  pulp::view::FrameClock* clock_ = nullptr;
  std::weak_ptr<const void> clock_liveness_;
  int activity_id_ = -1;
  bool pressed_ = false;
};

} // namespace pulp_importer_native_nodal
