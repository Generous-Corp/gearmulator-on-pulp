#pragma once

#include "nodal_rml_backend_view.hpp"
#include "nodal_rml_canvas_renderer.hpp"
#include "nodal_rml_input_router.hpp"

#include <pulp/view/drag_drop.hpp>
#include <pulp/view/plugin_view_host.hpp>
#include <pulp/view/view.hpp>
#include <pulp/view/frame_clock.hpp>
#include "nodal_editor_scale.hpp"
#include <pulp/view/context_menu.hpp>
#include <pulp/view/pointer_dispatch.hpp>
#include <pulp/runtime/trace.hpp>

#include <cstdint>
#include <memory>
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <cstdio>
#include <cstdlib>

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace pulp_importer_native_nodal {
// The backing scale factor of the window a host NSView is in (2 on a Retina display); 0 without a
// window or off Apple platforms. Plain objc_msgSend keeps this header C++.
inline float nodal_window_backing_scale(void* native_view) {
#if defined(__APPLE__)
  if (!native_view) return 0.0f;
  // void* receivers: no id, so the header compiles as C++ and as Objective-C++ with ARC
  using PointerMsg = void* (*)(void*, SEL);
  using DoubleMsg = double (*)(void*, SEL);
  void* window = reinterpret_cast<PointerMsg>(objc_msgSend)(native_view, sel_registerName("window"));
  if (!window) return 0.0f;
  return static_cast<float>(reinterpret_cast<DoubleMsg>(objc_msgSend)(window, sel_registerName("backingScaleFactor")));
#else
  (void)native_view;
  return 0.0f;
#endif
}
}  // namespace pulp_importer_native_nodal

namespace pulp_importer_native_nodal {

// A host-facing View wrapper for the imported RmlUi session.  The wrapper is
// intentionally renderer-neutral: Pulp's Canvas/Skia/Dawn renderer is owned
// by the host, while the RmlUi backend receives the same UI-thread lifecycle
// and pointer events through this View.  A format adapter can therefore return
// this object from Processor::create_view() without inventing a second editor
// lifecycle.  The injected RenderInterface is responsible for lowering the
// recorded RmlUi commands to the active Canvas implementation.
class NodalRmlView final : public pulp::view::View, public pulp::view::DropReceiver {
  struct Session;

 public:
  NodalRmlView(pulp::view::rmlui::AssetProvider& assets,
               pulp::view::rmlui::RenderInterface& renderer,
               pulp::view::rmlui::LuaInterface& lua,
               pulp::view::rmlui::ActionSink* actions,
               NodalRmlHostAccess& access, std::uint32_t width,
               std::uint32_t height, std::string_view document)
      : access_(access),
        session_(std::make_unique<Session>(assets, lua, actions, access, width,
                                           height, document)) {
    (void)renderer;
    set_bounds({0.0f, 0.0f, static_cast<float>(width),
                static_cast<float>(height)});
    live_views().push_back(this);
    acquire_runtime();
    install_context_press();
    // keys and text reach the document's fields, the browser's list and trees
    set_focusable(true);
  }

  // Production adapters own the asset and Lua providers for the lifetime of
  // the session.  Keeping ownership there prevents a format adapter from
  // accidentally destroying a provider while RmlUi still retains callbacks,
  // and lets an open session outlive the view that created it.
  NodalRmlView(std::unique_ptr<pulp::view::rmlui::AssetProvider> assets,
               std::unique_ptr<pulp::view::rmlui::LuaInterface> lua,
               std::unique_ptr<pulp::view::rmlui::ActionSink> actions,
               NodalRmlHostAccess& access, std::uint32_t width,
               std::uint32_t height, std::string_view document)
      : access_(access),
        session_(std::make_unique<Session>(std::move(assets), std::move(lua),
                                           std::move(actions), access, width,
                                           height, document)) {
    set_bounds({0.0f, 0.0f, static_cast<float>(width),
                static_cast<float>(height)});
    live_views().push_back(this);
    acquire_runtime();
    install_context_press();
    // keys and text reach the document's fields, the browser's list and trees
    set_focusable(true);
  }

  ~NodalRmlView() override {
    *chords_alive_ = false;
    // MIDI Learn mode belongs to the editor that shows its overlays.
    if (!host_released_ && session_ && session_->open) access_.rml_set_midi_learn_mode(false);
    detach_activity();
    auto& views = live_views();
    views.erase(std::remove(views.begin(), views.end(), this), views.end());
    if (!session_ || runtime_owner() != this) return;
    runtime_owner() = nullptr;
    // Keep the live document for the next editor of this instance. Hosts
    // destroy an editor view on close and create a new one on reopen;
    // rebuilding the document costs ~50 ms, adopting it costs nothing.
    if (session_->open && session_->owned_assets) {
      end_pointer_activity();
      session_->view = nullptr;
      drop_parked_session();
      parked_session() = session_.release();
    }
  }

  // Close a parked session that belongs to `access`. The owning processor
  // calls this before it is destroyed: a parked session reads it.
  static void release_parked_session(const NodalRmlHostAccess& access) {
    if (auto* parked = parked_session(); parked && &parked->access == &access)
      drop_parked_session();
  }

  // The processor behind `access` is being destroyed. Hosts (Logic among
  // them) can keep an editor view alive after its plug-in instance is gone,
  // and every session reads its processor through `access`: a later paint or
  // click would touch freed memory. Close every session that reads `access`
  // now, while the processor is still whole (closing ends focus sessions and
  // gestures through it), and leave each such view inert: it paints a
  // neutral panel, takes no input, and never reads `access` again. The
  // processor calls this first thing in its destructor, on the UI thread
  // that owns its views.
  static void release_host(const NodalRmlHostAccess& access) {
    release_parked_session(access);
    for (auto* view : live_views())
      if (&view->access_ == &access) view->detach_host();
  }

  [[nodiscard]] bool host_released() const noexcept { return host_released_; }

  void on_frame_clock_changed() override {
    detach_activity();
    if (host_released_) return;
    if (auto* clock = frame_clock()) {
      // A host window attached this editor. If another editor took the
      // RmlUi runtime while this one was out of a window, take it back.
      if (!session_->open && evicted_) {
        acquire_runtime();
        request_repaint();
      }
      activity_clock_ = clock;
      activity_liveness_ = clock->liveness_token();
      activity_id_ = clock->subscribe_activity([this](float dt) {
        invalidate_frame_if_changed(dt);
      });
    }
  }
  void advance_animations(float dt) override {
    if (host_released_) return;
    if (activity_id_ < 0) invalidate_frame_if_changed(dt);
  }

  NodalRmlView(const NodalRmlView&) = delete;
  NodalRmlView& operator=(const NodalRmlView&) = delete;

  [[nodiscard]] pulp::view::rmlui::Status status() const noexcept {
    if (host_released_) return pulp::view::rmlui::Status::not_open;
    return session_->backend.script_failed() ? pulp::view::rmlui::Status::rejected : session_->status;
  }
  [[nodiscard]] bool document_open() const noexcept { return !host_released_ && session_->open; }
  // The live RmlUi backend of the current session (tests and diagnostics).
  [[nodiscard]] NodalRmlBackendView& backend_view() noexcept { return session_->backend; }
  std::pair<int, int> automation_selftest() {
    if (host_released_) return {0, 0};
    return session_->router.automation_selftest();
  }

  // The backing scale the asset provider lays px lengths out for, shared with it. Checked at every
  // paint against the window the editor shows in; a change (a window moved between a Retina and a
  // standard display) reloads the style sheets, as the original lays out again at its new dp ratio.
  void set_pixels_per_point(std::shared_ptr<float> value) { pixels_per_point_ = std::move(value); }
  void follow_backing_scale() {
    if (!pixels_per_point_) return;
    auto* host = plugin_view_host();
    const float scale = host ? nodal_window_backing_scale(host->native_handle()) : 0.0f;
    if (scale <= 0.0f || scale == *pixels_per_point_) return;
    *pixels_per_point_ = scale;
    if (session_->open) {
      session_->backend.reload_style_sheets();
      request_repaint();
    }
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    // Keep the RmlUi production view visible in the existing Pulp trace
    // taxonomy.  The shared SDK intentionally has no `view-rmlui` category
    // yet; using the declared `render` category with a stable RmlUi-specific
    // name keeps this source compatible with both tracing-enabled and release
    // builds without adding a second category registry.  This is UI-thread
    // instrumentation only and never runs in the realtime audio callback.
    PULP_TRACE_SCOPE_NAMED("render", "rmlui_paint");
    install_patch_chords();
    follow_backing_scale();
    if (!visible_in_tree()) return;
    if (host_released_) {
      // The plug-in instance is gone; draw a neutral panel and nothing that
      // would read it.
      const auto& area = bounds();
      canvas.set_fill_color(pulp::canvas::Color::rgba(0.11f, 0.11f, 0.12f, 1.0f));
      canvas.fill_rect(0.0f, 0.0f, area.width, area.height);
      return;
    }
    // An evicted editor reclaims the runtime on paint only from an owner
    // that no host window shows; two visible editors would otherwise trade
    // it on every frame.
    if (!session_->open && evicted_ && frame_clock() &&
        (runtime_owner() == nullptr || !runtime_owner()->frame_clock()))
      acquire_runtime();
    if (session_->open && access_.rml_document_generation() != session_->loaded_document_generation) {
      // The product asked for its document again (the Settings window's renderer toggle).
      session_->backend.close();
      open_document();
      if (!session_->open && runtime_owner() == this) runtime_owner() = nullptr;
    }
    if (session_->open && access_.rml_page() != session_->loaded_page) {
      // The imported skin's tabgroup/tabpage attributes are framework-specific;
      // the RmlUi backend does not apply them. Toggle the page roots in the
      // live document. The input router already holds every page's controls
      // and filters hits by the active page, so it needs nothing new. Only a
      // document without page roots falls back to a reload, where
      // NodalRmlBundleAssets marks the active root visible at load.
      const auto page = access_.rml_page();
      if (session_->backend.show_page(page)) {
        session_->loaded_page = page;
      } else {
        session_->backend.close();
        open_document();
        if (!session_->open && runtime_owner() == this) runtime_owner() = nullptr;
      }
    }
    if (!session_->open && evicted_) {
      // Another visible editor holds the runtime. Say so instead of
      // presenting an empty panel; a click here takes the runtime back.
      const auto& area = bounds();
      canvas.set_fill_color(pulp::canvas::Color::rgba(0.11f, 0.11f, 0.12f, 1.0f));
      canvas.fill_rect(0.0f, 0.0f, area.width, area.height);
      canvas.set_fill_color(pulp::canvas::Color::rgba(0.78f, 0.78f, 0.80f, 1.0f));
      canvas.set_font("Helvetica", 14.0f);
      canvas.set_text_align(pulp::canvas::TextAlign::center);
      canvas.fill_text("Nodal is active in another window. Click to edit here.",
                       area.width * 0.5f, area.height * 0.5f);
      return;
    }
    // Snapshot before synchronizing: a host publication arriving during paint
    // must still schedule the following frame instead of being acknowledged
    // without ever reaching the visible controls.
    const auto generation = access_.rml_model_generation();
    if (session_->open) (void)session_->backend.sync_model();
    session_->sink.bind(canvas);
    if (session_->open) session_->backend.render();
    session_->sink.unbind();
    painted_generation_ = generation;
    rendered_ = true;
  }

  void on_mouse_down(pulp::view::Point position) override {
    PULP_TRACE_SCOPE_NAMED("state", "rmlui_mouse_down");
    if (host_released_) return;
    // One press, one action. Some event sources deliver each mouse-down (and
    // mouse-up) twice with the same timestamp; cmux-cua's clicks reach REAPER
    // and plain AppKit windows that way. The router acts on the press, so a
    // repeated press flipped a toggle twice (Sync, Ring Mod, Unison and
    // Distortion did nothing) while choice buttons hid it. A second press at
    // the same point before a release is that duplicate: drop it, as AppKit
    // controls and the original framework buttons do. A press elsewhere while one
    // is open means the host lost a release; close that gesture first.
    if (press_open_) {
      if (std::abs(position.x - press_position_.x) < 0.5f &&
          std::abs(position.y - press_position_.y) < 0.5f)
        return;
      end_pointer_activity();
    }
    press_open_ = true;
    press_position_ = position;
    // Clicking an editor whose runtime another editor took makes it live.
    // The activating click is consumed: the user could not see the control
    // under the pointer, so it must not also turn a knob or press a button.
    if (!session_->open && evicted_) {
      acquire_runtime();
      request_repaint();
      return;
    }
    if (!session_->open) return;
    (void)session_->backend.sync_model();
    if (session_->backend.script_failed()) return;
    // In MIDI Learn mode a press on a control's overlay starts learning for it and does
    // nothing else, so no parameter changes while mapping; the rest of the control still works.
    if (access_.rml_midi_learn_mode()) {
      const auto parameter = session_->router.learn_overlay_parameter_at(position.x, position.y);
      if (!parameter.empty()) {
        (void)access_.rml_midi_learn_click(parameter);
        learn_press_ = true;
        request_repaint();
        return;
      }
    }
    // RmlUi keeps the pointer position separately from the button state.  A
    // host may deliver the first event as button-down without a preceding
    // motion event, so publish the coordinates before changing the button
    // state.  Without this, Cocoa/CLAP clicks are accepted by the host view
    // but hit-test at the stale origin and never reach the imported control.
    // Keep the compatibility router in the event path for every page. It
    // owns the imported control semantics (including main/performance knobs).
    // The live DOM owns browser list/tree geometry and selection. A consumed
    // event has one owner: forwarding its button-down to RmlUi as well would
    // invoke the same action again on the source element's Click event.
    const bool router_consumed = session_->router.down(position.x, position.y);
    session_->routed_pointer = router_consumed;
    session_->backend.mouse_move(static_cast<int>(position.x),
                        static_cast<int>(position.y));
    if (router_consumed) {
      session_->backend.routed_pointer_activity(true, true);
      // A part button selects its part on the press, as the router does for every button; it is also a drag
      // source (a part dropped on a user bank or another part). Its press reaches the document only once
      // the pointer has moved past a threshold, so a plain click never becomes a drag.
      part_press_pending_ = session_->router.pressed_button().starts_with("PerfSlotActive");
      part_press_at_ = position;
      return;
    }
    session_->backend.mouse_down(0, press_modifiers_);
  }
  void on_mouse_up(pulp::view::Point position) override {
    PULP_TRACE_SCOPE_NAMED("state", "rmlui_mouse_up");
    if (host_released_) return;
    // The duplicate of a release that already closed the press (see
    // on_mouse_down) must not reach RmlUi as a second click.
    if (!press_open_) return;
    press_open_ = false;
    if (learn_press_) {
      learn_press_ = false;
      return;
    }
    if (!session_->open) return;
    (void)session_->backend.sync_model();
    session_->router.up(position.x, position.y);
    session_->backend.mouse_move(static_cast<int>(position.x),
                        static_cast<int>(position.y));
    part_press_pending_ = false;
    if (part_drag_) {
      // the drop of a part dragged from its button (unless the OS drag took it out of the editor)
      part_drag_ = false;
      if (!drag_handed_out_) session_->backend.mouse_up(0, press_modifiers_);
      drag_handed_out_ = false;
    }
    if (session_->routed_pointer) {
      session_->backend.routed_pointer_activity(false);
      session_->routed_pointer = false;
      return;
    }
    if (drag_handed_out_) {
      // the document's drag already ended when the OS drag took over
      drag_handed_out_ = false;
      return;
    }
    session_->backend.mouse_up(0, press_modifiers_);
    press_modifiers_ = 0;
  }
  void on_mouse_drag(pulp::view::Point position) override {
    PULP_TRACE_SCOPE_NAMED("state", "rmlui_mouse_drag");
    if (host_released_ || learn_press_) return;
    if (session_->open) {
      // Routed knob drags already have an authoritative value path through
      // the compatibility router. A full DOM/model sync on every pointer
      // sample stalls the gesture behind Lua/RmlUi work and makes Logic feel
      // sluggish. Sync at gesture start and at the next frame boundary.
      if (!session_->routed_pointer) (void)session_->backend.sync_model();
      if (session_->backend.script_failed()) return;
      session_->router.drag(position.x, position.y);
      if (session_->routed_pointer) session_->backend.routed_pointer_activity(true);
      if (part_press_pending_ && std::hypot(position.x - part_press_at_.x, position.y - part_press_at_.y) > kPartDragThreshold) {
        // past the threshold: the held press, then this move, start the document's drag of the part
        part_press_pending_ = false;
        part_drag_ = true;
        session_->backend.mouse_move(static_cast<int>(part_press_at_.x), static_cast<int>(part_press_at_.y));
        session_->backend.mouse_down(0, press_modifiers_);
      }
      if (part_drag_) {
        session_->backend.mouse_move(static_cast<int>(position.x), static_cast<int>(position.y));
        drag_out_of_editor(position);
      }
      // Once the compatibility router owns a knob gesture, forwarding every
      // drag sample into the DOM adds layout/event work without changing the
      // control state. The initial mouse-down already established the DOM
      // hover target; keep DOM motion for unclaimed gestures only.
      if (!session_->routed_pointer) {
        session_->backend.mouse_move(static_cast<int>(position.x),
                            static_cast<int>(position.y));
        drag_out_of_editor(position);
      }
      // Routed writes bypass RmlUi's native input invalidation. Updating the
      // parameter is not a paint request; without this, AU hosts paint only
      // at mouse-down and the knob appears frozen throughout the gesture.
      request_repaint();
    }
  }
  // A drag of patches that leaves the editor continues as the host's file drag, as the original's
  // juceRmlUi::RmlDrag does with framework: the patches are written to a .mid and the OS drag takes over.
  // The OS drag owns the release, so the document's drag ends here, dropped on nothing.
  void drag_out_of_editor(pulp::view::Point position) {
    std::vector<std::string> files;
    std::string name;
    if (!session_->backend.drag_out(static_cast<int>(position.x), static_cast<int>(position.y), files, name)) return;
    pulp::view::FileDragRequest request;
    request.file_paths = std::move(files);
    request.root_position = position;
    request.display_name = std::move(name);
    const bool started = start_file_drag(request);
    if (std::getenv("PULP_GUI_PROBE_PM"))
      std::printf("AU_BROWSER_DRAG_OUT_STARTED %d\n", started ? 1 : 0);
    if (!started) return;
    session_->backend.mouse_up(0, press_modifiers_);
    press_modifiers_ = 0;
    drag_handed_out_ = true;
  }

  void on_hover_move(pulp::view::Point position) override {
    if (host_released_) return;
    if (!session_->open) return;
    session_->backend.mouse_move(static_cast<int>(position.x), static_cast<int>(position.y));
    request_repaint();
  }
  void on_mouse_leave() override {
    PULP_TRACE_SCOPE_NAMED("state", "rmlui_mouse_leave");
    if (host_released_) return;
    if (session_->open) {
      (void)session_->backend.sync_model();
      session_->backend.mouse_leave();
    }
  }
  void on_mouse_event(const pulp::view::MouseEvent& event) override {
    if (host_released_) return;
    if (!event.is_wheel) {
      // The host delivers a press here, with its modifiers, before the legacy
      // on_mouse_down: keep them for that button-down and its release (Cmd and
      // Shift selections in the browser's trees and list).
      if (event.is_down) press_modifiers_ = rml_modifiers(event.modifiers);
      View::on_mouse_event(event);
      return;
    }
    if (!session_->open || session_->backend.script_failed()) return;
    // The portable host wheel dispatcher supplies root coordinates. Resolve
    // them here even when this editor is nested inside a host-owned view.
    auto* root = static_cast<pulp::view::View*>(this);
    while (root->parent()) root = root->parent();
    const auto position = pulp::view::point_to_local(event.window_position, this, root);
    const int modifiers = rml_modifiers(event.modifiers);
    session_->backend.mouse_move(static_cast<int>(position.x), static_cast<int>(position.y), modifiers);
    // Pulp scroll containers consume pixel distances; RmlUi's pinned context
    // consumes wheel units of 80dp. Preserve the host's right/down signs.
    constexpr float pixels_per_wheel_unit = 80.0f;
    session_->backend.mouse_wheel(event.scroll_delta_x / pixels_per_wheel_unit,
                         event.scroll_delta_y / pixels_per_wheel_unit, modifiers);
    request_repaint();
  }
  // Cmd+C copies the current patch and Cmd+V replaces it from the clipboard,
  // unless a text field has focus, where they are the field's own copy and
  // paste. Both are offered to the host's key-equivalent path, which is the one
  // chords take on macOS, through the root's global key hook; any other chord
  // stays with the host.
  bool patch_chord(const pulp::view::KeyEvent& event) {
    if (host_released_ || !session_->open || !event.is_down) return false;
    if (!(event.modifiers & (pulp::view::kModCmd | pulp::view::kModMeta)) ||
        (event.modifiers & (pulp::view::kModShift | pulp::view::kModAlt)))
      return false;
    const auto key = rml_key(event.key);
    if (key != Rml::Input::KI_C && key != Rml::Input::KI_V) return false;
    if (session_->backend.text_focus()) return false;
    NodalMenuAction action;
    action.kind = key == Rml::Input::KI_C ? NodalMenuAction::Kind::CopyPatch
                                          : NodalMenuAction::Kind::ReplacePatch;
    (void)access_.rml_run_menu_action(action);
    request_repaint();
    return true;
  }

  // Escape leaves MIDI Learn mode, else closes an open Settings window (the
  // original's order), and is otherwise left alone, for the host (which closes
  // the plug-in window with it, for one).
  bool learn_escape(const pulp::view::KeyEvent& event) {
    if (host_released_ || !session_->open || !event.is_down ||
        event.key != pulp::view::KeyCode::escape)
      return false;
    if (access_.rml_midi_learn_mode()) {
      access_.rml_set_midi_learn_mode(false);
    } else if (session_->backend.settings_open() && !session_->backend.text_focus()) {
      // a field in the window being edited takes Esc first (it cancels the edit)
      session_->backend.close_settings();
    } else {
      return false;
    }
    request_repaint();
    return true;
  }

  // The root view (this view itself when it is the root) is the one the host's
  // key-equivalent path asks, so the hook goes on it at the first paint. The closure outlives this view
  // when the root does, and then does nothing.
  void install_patch_chords() {
    if (chords_root_) return;
    pulp::view::View* root = this;
    while (root->parent()) root = root->parent();
    chords_root_ = root;
    auto previous = root->on_global_key;
    root->on_global_key = [this, alive = chords_alive_, previous](const pulp::view::KeyEvent& event) {
      if (*alive && (patch_chord(event) || learn_escape(event))) return true;
      return previous && previous(event);
    };
  }

  // Keys go to the document while something in it holds focus (a field, the
  // browser's list or trees) or a popup/menu is open; otherwise the host keeps
  // them, so its own shortcuts (transport) still work over the editor.
  bool on_key_event(const pulp::view::KeyEvent& event) override {
    if (host_released_ || !session_->open) return false;
    const auto key = rml_key(event.key);
    if (key == Rml::Input::KI_UNKNOWN) return false;
    if (patch_chord(event) || learn_escape(event)) return true;
    if (!session_->backend.popup_active() && !session_->backend.key_focus_in_document()) return false;
    // A printable key into a text field is text: declined here, the host hands it to AppKit's
    // text input, which arrives as on_text_input (dead keys and IME included).
    const auto code = static_cast<int>(event.key);
    if (session_->backend.text_focus() && code >= 32 && code < 127 &&
        !(event.modifiers & (pulp::view::kModCtrl | pulp::view::kModCmd | pulp::view::kModMeta)))
      return false;
    const auto modifiers = rml_modifiers(event.modifiers);
    if (event.is_down)
      session_->backend.key_down(key, modifiers);
    else
      session_->backend.key_up(key, modifiers);
    request_repaint();
    return true;
  }

  void on_text_input(const pulp::view::TextInputEvent& event) override {
    if (host_released_ || !session_->open || !session_->backend.text_focus()) return;
    session_->backend.text_input(event.text);
    request_repaint();
  }

  // The SDK lends a plug-in view the DAW's keyboard only for text entry or a bounded navigation
  // interaction: a field with focus, a menu/popup/editor that is open, or the browser's list or
  // trees after a click into them. A click elsewhere in the document moves RmlUi's focus away
  // and the keyboard returns to the host.
  [[nodiscard]] bool accepts_text_input() const override {
    return !host_released_ && session_->open && session_->backend.text_focus();
  }
  [[nodiscard]] bool accepts_navigation_input() const override {
    return !host_released_ && session_->open &&
           (session_->backend.popup_active() || session_->backend.key_focus_in_document() ||
            access_.rml_midi_learn_mode());
  }

  // Files dragged in from the desktop or another application, as the host's drop target delivers them
  // (enter and every move, leave, drop). The document decides where they land, as the original does
  // with juceRmlUi::RmlDrag: Data Sources and User take them as sources and banks, a user bank's rows
  // copy them in.
  bool accept_drag(const pulp::view::DropData& data, pulp::view::Point local) override {
    if (host_released_ || !session_->open || data.type != pulp::view::DropData::Type::files || data.file_paths.empty())
      return false;
    const bool taken = session_->backend.file_drag(NodalRmlPatchManagerPage::FileDrag::over, data.file_paths,
                                                   static_cast<int>(local.x), static_cast<int>(local.y));
    if (taken) request_repaint();
    return taken;
  }

  void leave_drag() override {
    if (host_released_ || !session_->open) return;
    if (session_->backend.file_drag(NodalRmlPatchManagerPage::FileDrag::exit, {}, 0, 0)) request_repaint();
  }

  bool accept_drop(const pulp::view::DropData& data, pulp::view::Point local) override {
    if (host_released_ || !session_->open || data.type != pulp::view::DropData::Type::files) return false;
    const bool taken = session_->backend.file_drag(NodalRmlPatchManagerPage::FileDrag::drop, data.file_paths,
                                                   static_cast<int>(local.x), static_cast<int>(local.y));
    if (taken) request_repaint();
    return taken;
  }

  [[nodiscard]] bool wants_mouse_input() const override {
    return !host_released_ && (session_->open || evicted_);
  }
  [[nodiscard]] bool wants_wheel_scroll() const override {
    return !host_released_ && session_->open;
  }

  [[nodiscard]] bool rendered() const noexcept { return rendered_; }

  std::shared_ptr<bool> chords_alive_ = std::make_shared<bool>(true);
  pulp::view::View* chords_root_ = nullptr;

 private:
  static Rml::Input::KeyIdentifier rml_key(pulp::view::KeyCode key) {
    using K = pulp::view::KeyCode;
    namespace I = Rml::Input;
    const auto code = static_cast<int>(key);
    if (code >= 'a' && code <= 'z') return static_cast<I::KeyIdentifier>(I::KI_A + (code - 'a'));
    if (code >= '0' && code <= '9') return static_cast<I::KeyIdentifier>(I::KI_0 + (code - '0'));
    if (code >= static_cast<int>(K::f1) && code <= static_cast<int>(K::f12))
      return static_cast<I::KeyIdentifier>(I::KI_F1 + (code - static_cast<int>(K::f1)));
    switch (key) {
      case K::left: return I::KI_LEFT;
      case K::right: return I::KI_RIGHT;
      case K::up: return I::KI_UP;
      case K::down: return I::KI_DOWN;
      case K::home: return I::KI_HOME;
      case K::end_: return I::KI_END;
      case K::page_up: return I::KI_PRIOR;
      case K::page_down: return I::KI_NEXT;
      case K::backspace: return I::KI_BACK;
      case K::delete_: return I::KI_DELETE;
      case K::tab: return I::KI_TAB;
      case K::enter: return I::KI_RETURN;
      case K::escape: return I::KI_ESCAPE;
      case K::space: return I::KI_SPACE;
      case K::semicolon: return I::KI_OEM_1;
      case K::apostrophe: return I::KI_OEM_7;
      default: return I::KI_UNKNOWN;
    }
  }

  static int rml_modifiers(uint16_t modifiers) {
    int result = 0;
    if (modifiers & pulp::view::kModCtrl) result |= Rml::Input::KM_CTRL;
    if (modifiers & pulp::view::kModShift) result |= Rml::Input::KM_SHIFT;
    if (modifiers & pulp::view::kModAlt) result |= Rml::Input::KM_ALT;
    if (modifiers & (pulp::view::kModMeta | pulp::view::kModCmd)) result |= Rml::Input::KM_META;
    return result;
  }

  // A right-click (the host's context press) is a right button press and release
  // in the document: the patch manager's trees and list open their menus on it.
  // Claiming it keeps the host's own menu away, as the original editor does.
  void install_context_press() {
    on_context_menu = [this](pulp::view::Point position) {
      if (host_released_ || !session_->open || session_->backend.script_failed()) return;
      (void)session_->backend.sync_model();
      // A right-click on a parameter, or one that a menu of the document
      // (the browser's lists and trees) claims, is not the editor's.
      const auto parameter = session_->router.parameter_name_at(position.x, position.y);
      // In MIDI Learn mode a right-click on a control's overlay cancels its learning or
      // clears its mapping; elsewhere on the control it opens the menu, which offers the exit.
      if (access_.rml_midi_learn_mode()) {
        const auto overlay = session_->router.learn_overlay_parameter_at(position.x, position.y);
        if (!overlay.empty()) {
          (void)access_.rml_midi_learn_context_click(overlay);
          request_repaint();
          return;
        }
      }
      const bool popup_before = session_->backend.popup_active();
      session_->backend.mouse_move(static_cast<int>(position.x), static_cast<int>(position.y));
      session_->backend.mouse_down(1);
      session_->backend.mouse_up(1);
      if (!popup_before && !session_->backend.popup_active()) (void)present_editor_menu(position, parameter);
      request_repaint();
    };
  }

  int press_modifiers_ = 0;
  // A press on a part button held back from the document until a drag starts (see on_mouse_down).
  static constexpr float kPartDragThreshold = 6.0f;  // view units, as the press
  bool part_press_pending_ = false;
  bool part_drag_ = false;
  pulp::view::Point part_press_at_{};
  std::shared_ptr<float> pixels_per_point_;  // see set_pixels_per_point
  bool drag_handed_out_ = false;  // a drag left the editor as the host's file drag
  // A press is open between a delivered mouse-down and its mouse-up.
  bool press_open_ = false;
  // The open press started learning, so its release and drag are not the document's.
  bool learn_press_ = false;
  pulp::view::Point press_position_{};
  std::function<double()> scale_current_;
  std::function<void(double)> scale_choose_;

  // The SDK backend admits one process-active RmlUi runtime (one context,
  // one Lua state), and hosts keep a closed editor's view alive after its
  // window closes (AU hosts release it late or never). Without a handoff the
  // first editor keeps the runtime forever and every later editor, on this
  // instance or another, opens rejected and paints nothing. The newest
  // editor therefore takes the runtime. When it edits the same instance at
  // the same size it adopts the displaced editor's open session as is;
  // otherwise the displaced session closes and a new one opens. A displaced
  // editor takes the runtime back when a host window attaches it again, when
  // it is clicked, or when it paints while the owner is out of every window.
  // UI thread only, like every other NodalRmlView member.
  static NodalRmlView*& runtime_owner() {
    static NodalRmlView* owner = nullptr;
    return owner;
  }

  // A process-global slot for an open session whose view the host
  // destroyed. Deliberately leaked at exit: a static destructor would run
  // RmlUi shutdown after the plug-in image may already be torn down.
  static Session*& parked_session() {
    static Session* parked = nullptr;
    return parked;
  }
  static void drop_parked_session() {
    auto*& parked = parked_session();
    delete parked;
    parked = nullptr;
  }

  static std::vector<NodalRmlView*>& live_views() {
    static std::vector<NodalRmlView*> views;
    return views;
  }

  void detach_host() {
    if (host_released_) return;
    if (session_) {
      if (session_->open) {
        end_pointer_activity();
        session_->backend.mouse_leave();
      }
      if (runtime_owner() == this) runtime_owner() = nullptr;
      // Destroying the session closes RmlUi and Lua while `access` is valid.
      session_.reset();
    }
    detach_activity();
    host_released_ = true;
    evicted_ = false;
    // Children such as the resize grip call into the processor too.
    for (std::size_t i = 0; i < child_count(); ++i) child_at(i)->set_visible(false);
    request_repaint();
  }

  void acquire_runtime() {
    if (host_released_) return;
    if (session_->open && runtime_owner() == this) return;
    auto* owner = runtime_owner();
    // A reopen of the same instance at the same size adopts the live
    // document instead of rebuilding the runtime, fonts, Lua and layout.
    if (owner && owner != this && owner->session_->reusable_by(*session_)) {
      owner->hand_session_to(*this);
      return;
    }
    if (auto* parked = parked_session(); parked && parked->reusable_by(*session_)) {
      if (owner && owner != this) owner->release_runtime();
      session_.reset(parked);
      parked_session() = nullptr;
      adopt_session();
      return;
    }
    if (owner && owner != this) owner->release_runtime();
    drop_parked_session();
    open_document();
    if (session_->open) adopt_session();
  }

  void adopt_session() {
    runtime_owner() = this;
    session_->view = this;
    evicted_ = false;
  }

  // Give the open session to `next` and keep its unopened one, so this view
  // can take a session back later without allocating providers again.
  void hand_session_to(NodalRmlView& next) {
    end_pointer_activity();
    session_->backend.mouse_leave();
    std::swap(session_, next.session_);
    session_->view = this;
    evicted_ = true;
    next.adopt_session();
  }

  void end_pointer_activity() {
    press_open_ = false;
    if (!session_->routed_pointer) return;
    session_->backend.routed_pointer_activity(false);
    session_->router.up(0.0f, 0.0f);
    session_->routed_pointer = false;
  }

  void release_runtime() {
    if (runtime_owner() == this) runtime_owner() = nullptr;
    if (!session_->open) return;
    end_pointer_activity();
    session_->backend.close();
    session_->open = false;
    evicted_ = true;
  }

  void invalidate_frame_if_changed(float dt) {
    if (host_released_) return;
    if (!session_->open || !visible_in_tree()) return;
    const bool labels_changed = session_->backend.advance_labels(dt);
    const bool patch_manager_changed = session_->backend.tick_patch_manager();
    for (NodalRmlPatchManagerPage::ProbeClick click;
         session_->open && session_->backend.take_patch_manager_probe_click(click);) {
      if (click.context) {
        if (on_context_menu) on_context_menu({click.x, click.y});
        continue;
      }
      on_mouse_down({click.x, click.y});
      on_mouse_up({click.x, click.y});
    }
    // A routed knob drag updates the AU surface immediately, while the model
    // generation is published asynchronously. Keep the view clock active for
    // the duration of that gesture so each host frame paints the newest knob
    // sprite instead of relying on a later generation edge.
    if (session_->routed_pointer) {
      request_repaint();
      return;
    }
    // Automation, preset recall and device feedback arrive without a mouse
    // event. Observe their publication edge on the host clock, not only from
    // paint(), which cannot schedule itself. Idle models stay idle.
    if (labels_changed || patch_manager_changed || session_->backend.wants_render_frame() ||
        access_.rml_model_generation() != painted_generation_ ||
        access_.rml_page() != session_->loaded_page ||
        access_.rml_document_generation() != session_->loaded_document_generation)
      request_repaint();
  }
  bool visible_in_tree() const {
    for(const pulp::view::View* view=this;view;view=view->parent())
      if(!view->visible()) return false;
    return true;
  }
  void detach_activity() {
    if (activity_clock_ && activity_id_ >= 0 && !activity_liveness_.expired())
      activity_clock_->unsubscribe_activity(activity_id_);
    activity_clock_ = nullptr;
    activity_id_ = -1;
    activity_liveness_.reset();
  }
  void open_document() {
    session_->open = false;
    session_->status = session_->backend.open(session_->width, session_->height);
    if (session_->status != pulp::view::rmlui::Status::ok) return;
    // Document elements keep these callbacks for the session's lifetime,
    // which can span several views; resolve the presenting view per call.
    auto* session = session_.get();
    session->backend.set_store_menu_presenter(
        [session] { return session->view && session->view->present_store_menu(); });
    session->router.set_store_menu_presenter(
        [session] { return session->view && session->view->present_store_menu(); });
    session->router.set_popup_active_query(
        [session] { return session->backend.popup_active(); });
    session_->status = load_product_fonts();
    if (session_->status != pulp::view::rmlui::Status::ok) {
      session_->backend.close();
      return;
    }
    session_->status = session_->backend.load_document(session_->document);
    if (session_->status != pulp::view::rmlui::Status::ok) {
      session_->backend.close();
      return;
    }
    pulp::view::rmlui::Asset asset;
    auto* provider = session_->assets;
    if (provider == nullptr) return;
    if (provider->load(session_->document, asset) == pulp::view::rmlui::Status::ok)
      session_->router.load(asset.bytes);
    session_->loaded_page = access_.rml_page();
    session_->loaded_document_generation = access_.rml_document_generation();
    session_->open = true;
  }

 public:
  // The editor scale menu: `current` reports the scale in percent that is in
  // effect, `choose` is told the percent the user picked.
  void set_scale_menu(std::function<double()> current, std::function<void(double)> choose) {
    scale_current_ = std::move(current);
    scale_choose_ = std::move(choose);
  }

  // The editor's menu for a right-click nothing in the document claimed: the
  // parameter's menu on a parameter's control, otherwise the general one. A
  // host without product menus offers the editor scale alone.
  bool present_editor_menu(pulp::view::Point anchor, const std::string& parameter) {
    const double current = scale_current_ ? scale_current_() : kNodalDefaultScalePercent;
    auto menu = access_.rml_context_menu(parameter, current);
    if (!menu.empty()) {
      const bool opened = session_->backend.open_menu(
          menu, anchor.x, anchor.y, [this](const NodalMenuAction& action) {
            if (action.kind == NodalMenuAction::Kind::SetScale) {
              if (scale_choose_) scale_choose_(static_cast<double>(action.number));
            } else {
              (void)access_.rml_run_menu_action(action);
            }
            request_repaint();
          });
      if (opened) return true;
    }
    // A control with no menu of its own keeps the right-click to itself.
    if (!parameter.empty()) return false;
    return present_scale_menu(anchor);
  }

  bool present_scale_menu(pulp::view::Point anchor) {
    if (!scale_choose_) return false;
    const double current = scale_current_ ? scale_current_() : kNodalDefaultScalePercent;
    std::vector<pulp::view::ContextMenu::Item> items;
    items.reserve(kNodalEditorScaleChoices.size());
    for (const int choice : kNodalEditorScaleChoices)
      items.push_back({choice, std::to_string(choice) + "%", true,
                       nodal_scale_is_choice(current, choice), false, false, false});
    auto* menu = pulp::view::ContextMenu::show(
        this, anchor, std::move(items),
        [this](std::optional<int> id) {
          if (id && scale_choose_) scale_choose_(static_cast<double>(*id));
        });
    if (menu) menu->set_z_index(10000);
    return menu != nullptr;
  }

 private:
  bool present_store_menu() {
    // with the patch manager, Store saves into the database's user banks, its menu at the click (n2x's
    // Editor::onBtSave); the editor's own Store menu remains for builds without it
    if (session_->backend.open_store_menu(press_position_.x, press_position_.y)) {
      request_repaint();
      return true;
    }
    const auto source_items = access_.rml_store_menu();
    if (source_items.empty()) return false;
    std::vector<pulp::view::ContextMenu::Item> items;
    items.reserve(source_items.size());
    for (const auto& source : source_items) {
      if (source.separator)
        items.push_back(pulp::view::ContextMenu::Item::make_separator());
      else
        items.push_back({static_cast<int>(source.id), source.label,
                         source.enabled, false, false, false, false});
    }
    // Store is authored at (560, 1065) in the 2275-wide source document.
    // Backend root fitting keeps this anchor aligned with the rendered button.
    const auto width = std::max(1.0f, bounds().width);
    const auto scale = width / 2275.0f;
    const pulp::view::Point anchor{560.0f * scale, (1065.0f + 47.0f) * scale};
    auto* menu = pulp::view::ContextMenu::show(
        this, anchor, std::move(items),
        [this](std::optional<int> id) {
          if (id) (void)access_.rml_store_menu_select(static_cast<uint32_t>(*id));
        });
    if (menu) menu->set_z_index(10000);
    return menu != nullptr;
  }

  pulp::view::rmlui::Status load_product_fonts() {
    using pulp::view::rmlui::FontFaceOptions;
    using pulp::view::rmlui::FontStyle;
    const auto load = [this](std::string_view path, std::string_view family,
                             FontFaceOptions options) {
      return session_->backend.load_font_face(path, family, options);
    };
    if (load("DSEG14Classic-BoldItalic.ttf", "DSEG14 Classic",
             FontFaceOptions{FontStyle::italic, 700, false, 0}) !=
        pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
    if (load("DSEG7Classic-BoldItalic.ttf", "DSEG7 Classic",
             FontFaceOptions{FontStyle::italic, 700, false, 0}) !=
        pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
    if (load("Roboto-VariableFont_wdth_wght.ttf", "Roboto",
             FontFaceOptions{FontStyle::normal, 0, true, 0}) !=
        pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
    if (load("Roboto-Italic-VariableFont_wdth_wght.ttf", "Roboto",
             FontFaceOptions{FontStyle::italic, 0, true, 0}) !=
        pulp::view::rmlui::Status::ok)
      return pulp::view::rmlui::Status::rejected;
    return pulp::view::rmlui::Status::ok;
  }

  class FrameSink final : public pulp::view::rmlui::RenderInterface {
   public:
    FrameSink() = default;
    void bind(pulp::canvas::Canvas& canvas) {
      renderer_ = std::make_unique<NodalRmlCanvasRenderer>(canvas, &textures_);
    }
    void unbind() { renderer_.reset(); }
    void begin_frame(std::uint32_t w, std::uint32_t h) override {
      if (renderer_) renderer_->begin_frame(w, h);
    }
    void submit(const pulp::view::rmlui::DrawCommand& command) override {
      if (renderer_) renderer_->submit(command);
    }
    void end_frame() override {
      if (renderer_) renderer_->end_frame();
    }
   private:
    std::unique_ptr<NodalRmlCanvasRenderer> renderer_;
    // Outlives each per-paint renderer so a texture is hashed once, not once
    // per draw per frame.
    NodalRmlTextureCache textures_;
  };

  // One open RmlUi document: its providers, the backend that owns the
  // context and Lua state, the input router and the frame sink. Heap
  // allocated so the references its members hold to each other survive a
  // move from one editor view to the next.
  struct Session {
    Session(pulp::view::rmlui::AssetProvider& asset_provider,
            pulp::view::rmlui::LuaInterface& lua,
            pulp::view::rmlui::ActionSink* actions, NodalRmlHostAccess& host,
            std::uint32_t w, std::uint32_t h, std::string_view doc)
        : router(host, static_cast<float>(w), static_cast<float>(h)),
          access(host), width(w), height(h), document(doc),
          assets(&asset_provider),
          backend(asset_provider, sink, lua, actions, host) {}
    Session(std::unique_ptr<pulp::view::rmlui::AssetProvider> asset_provider,
            std::unique_ptr<pulp::view::rmlui::LuaInterface> lua,
            std::unique_ptr<pulp::view::rmlui::ActionSink> actions,
            NodalRmlHostAccess& host, std::uint32_t w, std::uint32_t h,
            std::string_view doc)
        : router(host, static_cast<float>(w), static_cast<float>(h)),
          access(host), width(w), height(h), document(doc),
          owned_assets(std::move(asset_provider)), assets(owned_assets.get()),
          owned_lua(std::move(lua)), owned_actions(std::move(actions)),
          backend(*owned_assets, sink, *owned_lua, owned_actions.get(), host) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Only sessions that own their providers can move between views; a
    // borrowed provider's lifetime belongs to whoever built that view.
    [[nodiscard]] bool reusable_by(const Session& fresh) const {
      return open && owned_assets && owned_lua && &access == &fresh.access &&
             width == fresh.width && height == fresh.height &&
             document == fresh.document;
    }

    FrameSink sink;
    NodalRmlInputRouter router;
    NodalRmlHostAccess& access;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string document;
    std::unique_ptr<pulp::view::rmlui::AssetProvider> owned_assets;
    pulp::view::rmlui::AssetProvider* assets = nullptr;
    std::unique_ptr<pulp::view::rmlui::LuaInterface> owned_lua;
    std::unique_ptr<pulp::view::rmlui::ActionSink> owned_actions;
    NodalRmlBackendView backend;
    // The view presenting this session, or null while parked.
    NodalRmlView* view = nullptr;
    std::uint8_t loaded_page = 0;
    std::uint64_t loaded_document_generation = 0;
    bool routed_pointer = false;
    pulp::view::rmlui::Status status = pulp::view::rmlui::Status::rejected;
    bool open = false;
  };

  NodalRmlHostAccess& access_;
  std::unique_ptr<Session> session_;
  std::uint64_t painted_generation_ = 0;
  pulp::view::FrameClock* activity_clock_ = nullptr;
  std::weak_ptr<const void> activity_liveness_;
  int activity_id_ = -1;
  // Lost the runtime to a newer editor; reopen on attach, click, or paint.
  bool evicted_ = false;
  // The processor behind access_ was destroyed; see release_host().
  bool host_released_ = false;
  bool rendered_ = false;
};

}  // namespace pulp_importer_native_nodal
