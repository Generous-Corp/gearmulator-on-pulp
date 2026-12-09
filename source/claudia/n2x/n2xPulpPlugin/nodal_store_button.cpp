#include "nodal_store_button.hpp"
#include "nodal_button_sprite.hpp"
#include <pulp/view/context_menu.hpp>

namespace pulp_importer_native_nodal {

NodalStoreButton::NodalStoreButton(std::function<Menu()> menu,
    std::function<void(NodalStoreMenuEntry)> submit,
    std::function<std::string()> poll)
    : menu_(std::move(menu)), submit_(std::move(submit)), poll_(std::move(poll)) {
  set_z_index(100);
}

NodalStoreButton::~NodalStoreButton() { detach_clock(); }

void NodalStoreButton::detach_clock() {
  if (clock_ && activity_id_ >= 0 && !clock_liveness_.expired())
    clock_->unsubscribe_activity(activity_id_);
  clock_ = nullptr;
  activity_id_ = -1;
}

void NodalStoreButton::on_frame_clock_changed() {
  detach_clock();
  if (!poll_ || !frame_clock()) return;
  clock_ = frame_clock();
  clock_liveness_ = clock_->liveness_token();
  activity_id_ = clock_->subscribe_activity([this](float) {
    const auto error = poll_();
    if (error.empty()) return;
    auto* root = static_cast<pulp::view::View*>(this);
    while (root->parent()) root = root->parent();
    if (auto* menu = pulp::view::ContextMenu::show(root, {20.0f, 20.0f},
        {{0, "Could not store patch: " + error, false}}, [](std::optional<int>) {}))
      menu->set_z_index(10000);
  });
}

void NodalStoreButton::on_mouse_down(pulp::view::Point) {
  pressed_ = true;
  request_repaint();
}

void NodalStoreButton::on_mouse_up(pulp::view::Point) {
  const bool was_pressed = pressed_;
  pressed_ = false;
  request_repaint();
  if (!was_pressed) return;
  if (!menu_ || !submit_) return;
  auto menu = menu_();
  if (menu.empty()) return;
  pulp::view::Point anchor{0.0f, local_bounds().height};
  // ContextMenu must be a child of the actual editor root, above all pages.
  // The panel underlay is a sibling and cannot own an interactive overlay.
  pulp::view::View* ancestor = this;
  while (ancestor->parent()) {
    const auto frame = ancestor->bounds();
    anchor.x += frame.x;
    anchor.y += frame.y;
    ancestor = ancestor->parent();
  }
  std::vector<pulp::view::ContextMenu::Item> items;
  for (std::size_t i = 0; i < menu.size(); ++i) {
    const auto& entry = menu[i];
    if (entry.operation == NodalStoreOperation::separator)
      items.push_back(pulp::view::ContextMenu::Item::make_separator());
    else
      items.push_back({static_cast<int>(i), entry.label});
  }
  auto* popup = pulp::view::ContextMenu::show(ancestor, anchor, std::move(items),
      [menu = std::move(menu), submit = submit_](std::optional<int> id) {
        if (!id || *id < 0 || static_cast<std::size_t>(*id) >= menu.size()) return;
        const auto& entry = menu[static_cast<std::size_t>(*id)];
        if (entry.operation != NodalStoreOperation::separator) submit(entry);
      });
  // Nodal's imported LED overlays have authored positive z-index values.
  // Being the last child alone does not place a popup above those siblings.
  if (popup) popup->set_z_index(10000);
}

void NodalStoreButton::paint(pulp::canvas::Canvas& canvas) {
  const auto size = local_bounds();
  canvas.draw_image_from_static_data_rect(kNodalRedButtonPng, kNodalRedButtonPngSize,
      0.0f, pressed_ ? 47.0f : 0.0f, 99.0f, 47.0f,
      0.0f, 0.0f, size.width, size.height);
}

} // namespace pulp_importer_native_nodal
