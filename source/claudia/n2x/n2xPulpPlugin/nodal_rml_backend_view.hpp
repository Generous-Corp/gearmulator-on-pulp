#pragma once

#include "nodal_rml_extension_host.hpp"
#include "nodal_rml_lua_lifecycle.hpp"
#include "nodal_rml_labels.hpp"
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/SystemInterface.h>
#include "nodal_rml_model_host.hpp"
#include "nodal_rml_parameter_overlays.hpp"
#include "nodal_performance_manifest.hpp"
#include "nodal_parameter_text.hpp"

#include <pulp/view/rmlui_backend.hpp>

#include <cstdint>
#include <memory>
#include <functional>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

// Maps the action IDs used by the imported RmlUi document to the product's
// authoritative browser/action seam. Unknown IDs fail closed instead of being
// treated as arbitrary parameter writes.
class NodalRmlActionSink final : public pulp::view::rmlui::ActionSink {
public:
  explicit NodalRmlActionSink(NodalRmlHostAccess &access) : access_(access) {}

  pulp::view::rmlui::Status invoke(std::string_view action) override {
    if (action == "PresetNext")
      return access_.rml_step_preset(true) ? pulp::view::rmlui::Status::ok
                                           : pulp::view::rmlui::Status::rejected;
    if (action == "PresetPrev")
      return access_.rml_step_preset(false) ? pulp::view::rmlui::Status::ok
                                            : pulp::view::rmlui::Status::rejected;
    return access_.rml_button_action(action)
               ? pulp::view::rmlui::Status::ok
               : pulp::view::rmlui::Status::rejected;
  }

private:
  NodalRmlHostAccess &access_;
};

// Product-facing lifecycle wrapper for the imported RmlUi editor.  The format
// adapter owns the renderer, asset and Lua providers; this class owns the
// model binding and makes partial startup fail closed.  It deliberately has
// no AU/CLAP or window types so the same wrapper can be attached to each host.
class NodalRmlBackendView final {
public:
  NodalRmlBackendView(pulp::view::rmlui::AssetProvider &assets,
                      pulp::view::rmlui::RenderInterface &renderer,
                      pulp::view::rmlui::LuaInterface &lua,
                      pulp::view::rmlui::ActionSink *actions,
                      NodalRmlHostAccess &access)
      : extension_host_(access),
        backend_(assets, renderer, lua, actions, &extension_host_),
        access_(access), labels_(access), assets_(assets),
        lua_lifecycle_(dynamic_cast<NodalRmlLuaLifecycle*>(&lua)) {
    register_extensions();
  }

  NodalRmlBackendView(const NodalRmlBackendView &) = delete;
  NodalRmlBackendView &operator=(const NodalRmlBackendView &) = delete;
  ~NodalRmlBackendView() { close(); }

  pulp::view::rmlui::Status open(std::uint32_t width, std::uint32_t height,
                                 std::string_view document) {
    auto status = open(width, height);
    if (status != pulp::view::rmlui::Status::ok)
      return status;
    status = load_document(document);
    if (status != pulp::view::rmlui::Status::ok)
      close();
    return status;
  }

  // Open and bind the product model without loading the document. Imported
  // skins may require fonts or other admitted resources to be registered
  // before RmlUi parses the document, otherwise CSS layout emits fallback
  // warnings and can cache the wrong metrics.
  pulp::view::rmlui::Status open(std::uint32_t width, std::uint32_t height) {
    close();
    if (!registration_ready_)
      return pulp::view::rmlui::Status::rejected;
    extension_host_.reset_for_open();
    auto status = backend_.open(width, height);
    if (status != pulp::view::rmlui::Status::ok)
      return status;
    // The SDK backend admits a single process-active context. Resolve it
    // only after successful open (RmlUi is uninitialised before that point).
    // Fail closed if that ownership contract changes instead of binding a
    // different editor's labels.
    if (Rml::GetNumContexts() != 1) {
      close();
      return pulp::view::rmlui::Status::rejected;
    }
    if (lua_lifecycle_ && !lua_lifecycle_->after_backend_open(assets_)) {
      close();
      return pulp::view::rmlui::Status::rejected;
    }
    context_ = Rml::GetContext(0);
    model_ = std::make_shared<NodalRmlModelHost>(access_);
    bound_fields_ = default_fields();
    status = backend_.bind_model("partCurrent", model_, bound_fields_);
    if (status != pulp::view::rmlui::Status::ok) {
      close();
      return status;
    }
    // The shared Usual Suspects patch-manager template owns its own model
    // namespace.  Bind the same product projection under that name so the
    // imported skin can render patch metadata without a framework data-model
    // provider.
    patch_fields_ = {"patchName", "patchDatasource", "patchCategories", "patchTags",
                     "patchRows", "status"};
    status = backend_.bind_model("patchmanager", model_, patch_fields_);
    if (status != pulp::view::rmlui::Status::ok) {
      close();
      return status;
    }
    last_model_generation_ = 0;
    return pulp::view::rmlui::Status::ok;
  }

  pulp::view::rmlui::Status load_document(std::string_view document) {
    if (!backend_.is_open())
      return pulp::view::rmlui::Status::not_open;
    labels_.detach();
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    settings_.reset();
    patch_manager_page_.reset();
    if (model_) model_->set_patch_manager_page(nullptr);
    const auto status = script_status(backend_.load_document(document));
    if (status == pulp::view::rmlui::Status::ok && context_) {
      labels_.attach(context_->GetDocument(context_->GetNumDocuments() - 1));
      cache_feedback_elements();
      feedback_dirty_ = true;
      attach_patch_manager_page();
      attach_settings();
    }
    return status;
  }

  // Must be set before load_document so every source button element receives
  // the same UI-thread presenter callback. The callback owns the popup and
  // routes its opaque item ids back through NodalRmlHostAccess.
  void set_store_menu_presenter(std::function<bool()> presenter) {
    extension_host_.set_store_menu_presenter(std::move(presenter));
  }

  bool popup_active() const {
    return extension_host_.popup_active() || (patch_manager_page_ && patch_manager_page_->overlay_active()) ||
           (settings_ && settings_->is_open());
  }

  // something in the document holds keyboard focus (a field, the browser's list or trees)
  bool key_focus_in_document() const {
    if (!context_) return false;
    const auto* focus = context_->GetFocusElement();
    return focus && focus != focus->GetOwnerDocument() && focus->GetTagName() != "body";
  }
  // a text field has keyboard focus
  bool text_focus() const {
    if (!context_) return false;
    const auto* focus = context_->GetFocusElement();
    return focus && (focus->GetTagName() == "textarea" ||
                     (focus->GetTagName() == "input" && focus->GetAttribute<Rml::String>("type", "text") == "text"));
  }

  void close() noexcept {
    // the patch manager page and Settings listen to document elements: they go first
    settings_.reset();
    if (model_) model_->set_patch_manager_page(nullptr);
    patch_manager_page_.reset();
    labels_.detach();
    context_ = nullptr;
    const bool was_open = backend_.is_open();
    backend_.close();
    if (was_open && lua_lifecycle_) lua_lifecycle_->after_backend_close();
    model_.reset();
    bound_fields_.clear();
    patch_fields_.clear();
    knobs_.clear();
    buttons_.clear();
    ranges_.clear();
    overlay_components_.clear();
    overlays_.forget();
    feedback_dirty_ = false;
    last_model_generation_ = 0;
  }

  [[nodiscard]] bool is_open() const noexcept { return backend_.is_open(); }

  // Show one page root and hide the other two in the live document, which
  // is what the source skin's tabgroup/tabpage pair does in framework. Every page
  // stays loaded, so a switch keeps scroll positions, browser selection and
  // Lua state, and costs a restyle instead of a document reload. Returns
  // false when the document has no such page roots; the caller reloads.
  bool show_page(std::uint8_t page) {
    if (!context_ || page >= 3) return false;
    static constexpr const char* kRoots[] = {"page_1_main", "page_2_browser",
                                             "page_3_perf"};
    Rml::Element* roots[3] = {};
    for (int i = 0; i < context_->GetNumDocuments(); ++i) {
      auto* document = context_->GetDocument(i);
      for (int root = 0; document && root < 3; ++root)
        if (!roots[root]) roots[root] = document->GetElementById(kRoots[root]);
    }
    for (auto* root : roots)
      if (!root) return false;
    for (int root = 0; root < 3; ++root)
      roots[root]->SetProperty("display", root == page ? "block" : "none");
    // Tab buttons reflect the active page through their checked state.
    feedback_dirty_ = true;
    return true;
  }
  // RmlUi caches bound values between frames. Republish after an authoritative
  // host mutation, but only when the host's publication edge changes.
  pulp::view::rmlui::Status sync_model() {
    if (!backend_.is_open()) return pulp::view::rmlui::Status::not_open;
    if (lua_lifecycle_) lua_lifecycle_->dispatch_frame();
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    labels_.sync();
    if (patch_manager_page_ &&
        patch_manager_page_->model_generation() != last_patch_manager_generation_) {
      last_patch_manager_generation_ = patch_manager_page_->model_generation();
      (void)dirty_fields("patchmanager", patch_fields_);
    }
    const auto generation = access_.rml_model_generation();
    if (generation == last_model_generation_)
      return pulp::view::rmlui::Status::ok;
    auto status = dirty_fields("partCurrent", bound_fields_);
    if (status != pulp::view::rmlui::Status::ok) return status;
    status = dirty_fields("patchmanager", patch_fields_);
    if (status == pulp::view::rmlui::Status::ok) {
      last_model_generation_ = generation;
      feedback_dirty_ = true;
    }
    return status;
  }

  void routed_pointer_activity(bool pressed, bool begin = false) {
    labels_.pointer_activity(pressed,
                             begin && context_ ? context_->GetHoverElement() : nullptr,
                             begin);
  }
  bool advance_labels(float dt) { return labels_.advance(dt); }
  bool script_failed() const noexcept { return lua_lifecycle_ && lua_lifecycle_->script_failed(); }
#if defined(PULP_RMLUI_HAS_LOG_SINK)
  // RmlUi log observation and per-load diagnostics from the SDK backend. The
  // sink stays installed across the close()/open() cycle of a page change.
  void set_log_sink(pulp::view::rmlui::LogSink sink) { backend_.set_log_sink(std::move(sink)); }
  [[nodiscard]] pulp::view::rmlui::LoadDiagnostics last_load_diagnostics() const noexcept {
    return backend_.last_load_diagnostics();
  }
#endif
  pulp::view::rmlui::Status script_status(pulp::view::rmlui::Status status) const {
    return script_failed() ? pulp::view::rmlui::Status::rejected : status;
  }
  bool wants_render_frame() const {
    // render() is a no-op once a script has failed, so a pending context
    // update can never be consumed; reporting it would make the host repaint
    // every frame for the rest of the editor's life.
    if (script_failed()) return false;
    return (context_ && context_->GetNextUpdateDelay() <= 0.0) ||
           (lua_lifecycle_ && lua_lifecycle_->wants_render_frame(context_));
  }
  void render() {
    if(script_failed()) return;
    tick_patch_manager();
    if(lua_lifecycle_ && context_)
      lua_lifecycle_->render_frame(context_,Rml::GetSystemInterface()->GetElapsedTime());
    if(script_failed()) return;
    labels_.sync();
    // The production Lua bridge renders the context without running
    // RmlUi's legacy Element::OnUpdate callback. Refresh live knob sprites at
    // the frame boundary so pointer frames stay visible above the panel.
    sync_parameter_overlays();
    if (feedback_dirty_) {
      sync_knob_sprites();
      sync_button_feedback();
      sync_range_feedback();
      feedback_dirty_ = false;
    }
    backend_.render();
  }
  pulp::view::rmlui::Status dirty(std::string_view field) {
    return backend_.dirty_model("partCurrent", field);
  }
  pulp::view::rmlui::Status load_font_face(
      std::string_view path, std::string_view family,
      pulp::view::rmlui::FontFaceOptions options = {}) {
    return backend_.load_font_face(path, family, options);
  }
  pulp::view::rmlui::Status dispatch_lua(std::string_view callback) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.dispatch_lua(callback));
  }
  pulp::view::rmlui::Status invoke_action(std::string_view action) {
    return backend_.invoke_action(action);
  }
  pulp::view::rmlui::Status select_browser_row(std::uint32_t row,
                                               bool program_mode) {
    return access_.rml_select_row(row, program_mode)
               ? pulp::view::rmlui::Status::ok
               : pulp::view::rmlui::Status::rejected;
  }
  pulp::view::rmlui::Status deselect_browser() {
    access_.rml_deselect();
    return pulp::view::rmlui::Status::ok;
  }
  pulp::view::rmlui::Status mouse_move(int x, int y, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_mouse_move(x, y, modifiers));
  }
  pulp::view::rmlui::Status mouse_down(int button, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_mouse_button_down(button, modifiers));
  }
  pulp::view::rmlui::Status mouse_up(int button, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_mouse_button_up(button, modifiers));
  }
  pulp::view::rmlui::Status mouse_wheel(float x, float y, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_mouse_wheel(x, y, modifiers));
  }
  // files dragged in from outside the editor, at view coordinates (the patch manager page takes them)
  bool file_drag(NodalRmlPatchManagerPage::FileDrag phase, const std::vector<std::string>& files, int x, int y) {
    if (script_failed() || !patch_manager_page_) return false;
    return patch_manager_page_->file_drag(phase, files, x, y);
  }
  bool open_store_menu(float x, float y) {
    return !script_failed() && patch_manager_page_ && patch_manager_page_->open_store_menu(x, y);
  }
  bool drag_out(int x, int y, std::vector<std::string>& files, std::string& name) {
    if (script_failed() || !patch_manager_page_) return false;
    return patch_manager_page_->drag_out(x, y, files, name);
  }
  // style sheets read again through the asset provider (the display's backing scale changed); the
  // documents keep their elements and state
  void reload_style_sheets() {
    if (!context_) return;
    for (int i = 0; i < context_->GetNumDocuments(); ++i)
      if (auto* document = context_->GetDocument(i)) document->ReloadStyleSheet();
  }
  pulp::view::rmlui::Status mouse_leave() { if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_mouse_leave()); }
  pulp::view::rmlui::Status key_down(int key, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_key_down(key, modifiers));
  }
  pulp::view::rmlui::Status key_up(int key, int modifiers = 0) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_key_up(key, modifiers));
  }
  pulp::view::rmlui::Status text_input(std::string_view text) {
    if (script_failed()) return pulp::view::rmlui::Status::rejected;
    return script_status(backend_.process_text_input(text));
  }

  static std::vector<std::string> default_fields() {
    std::vector<std::string> fields{"part",
            "Lfo2Dest_value",
            "Cutoff_value",
            "Osc2Pitch_value",
            "Osc1Waveform_value",
            "OctaveShift_value",
            "ArpRange_value",
            "FilterEnvA_value",
            "Lfo1Rate_value",
            "Lfo1Waveform_value",
            "Lfo1Dest_value",
            "Resonance_value",
            "FilterType_value",
            "FilterEnvAmount_value",
            "Sync_value",
            "AmpEnvA_value",
            "AmpEnvD_value",
            "AmpEnvS_value",
            "AmpEnvR_value",
            "FilterEnvD_value",
            "FilterEnvS_value",
            "FilterEnvR_value",
            "ModEnvA_value",
            "ModEnvD_value",
            "ModEnvLevel_value",
            "Lfo2Rate_value",
            "Lfo1Level_value",
            "Osc2Waveform_value",
            "Osc2PitchFine_value",
            "FmDepth_value",
            "PulseWidth_value",
            "Mix_value",
            "Gain_value",
            "FilterKeytrack_value",
            "FilterVelocity_value",
            "Distortion_value",
            "Auto_value",
            "ModEnvDest_value",
            "Osc2Keytrack_value",
            "Portamento_value",
            "VoiceMode_value",
            "Unison_value",
            "ModwheelDest_value",
            "Lfo2Dest_text",
            "patchName",
            "patchDatasource",
            "patchCategories",
            "patchTags",
            "status"};
    fields.reserve(fields.size() + kNodalPerformanceManifest.size());
    for (const auto &spec : kNodalPerformanceManifest)
      fields.emplace_back(std::string(spec.id) + "_value");
    return fields;
  }

private:
  void cache_feedback_elements() {
    knobs_.clear();
    buttons_.clear();
    ranges_.clear();
    overlay_components_.clear();
    overlays_.forget();
    if (!context_) return;
    for (int i = 0; i < context_->GetNumDocuments(); ++i) {
      auto* document = context_->GetDocument(i);
      if (!document) continue;
      Rml::ElementList elements;
      document->QuerySelectorAll(elements, "*");
      for (auto* element : elements) {
        if (!element) continue;
        // Every control bound to a parameter can carry a lock or link mark.
        if (const auto tag = element->GetTagName();
            tag == "knob" || tag == "button" || tag == "combo" || tag == "input") {
          if (auto parameter = nodal_knob_binding(*element); !parameter.empty())
            overlay_components_.push_back({element, std::move(parameter)});
        }
        if (element->GetTagName() == "knob") knobs_.push_back(element);
        else if (element->GetTagName() == "button") buttons_.push_back(element);
        else if (element->GetTagName() == "input" &&
                 element->GetAttribute<Rml::String>("type", "") == "range" &&
                 !element->GetAttribute<Rml::String>("param", "").empty())
          ranges_.push_back(element);
      }
    }
  }

  // The lock and link marks follow the parameters' state on every frame that
  // paints; a mark that moved or appeared needs the frame to be drawn again.
  void sync_parameter_overlays() {
    if (overlay_components_.empty()) return;
    access_.rml_midi_learn_tick();
    if (overlays_.sync(overlay_components_,
                       [this](std::string_view parameter) {
                         return access_.rml_parameter_overlay(parameter);
                       },
                       [this](std::string_view parameter) {
                         return access_.rml_midi_learn_overlay(parameter);
                       }))
      feedback_dirty_ = true;
  }

  void sync_knob_sprites() {
    for (auto* knob : knobs_) {
      if (knob) update_nodal_knob_sprite(*knob, knob->GetAttribute<int>("value", 0));
    }
  }

  void sync_button_feedback() {
    for (auto* button : buttons_) {
        if (!button) continue;
        const auto parameter = button->GetAttribute<Rml::String>("param", "");
        if (!parameter.empty()) {
          if (const auto value = access_.rml_read_visual_parameter(parameter)) {
            const auto authored_on_text = button->GetAttribute<Rml::String>("valueOn", "");
            const auto authored_off_text = button->GetAttribute<Rml::String>("valueOff", "");
            const int authored_on = authored_on_text.empty() ? -1 : std::atoi(authored_on_text.c_str());
            const int authored_off = authored_off_text.empty() ? -1 : std::atoi(authored_off_text.c_str());
            const int value_on = authored_on == -1 && authored_off == -1 ? 1 : authored_on;
            button->SetAttribute("value", *value);
            button->SetPseudoClass("checked", *value == value_on);
          }
          continue;
        }
        if (const auto feedback = nodal_rml_special_button_feedback(access_, button->GetId())) {
          button->SetPseudoClass("checked", feedback->checked);
          if (feedback->opacity)
            button->SetProperty(Rml::PropertyId::Opacity,
                                Rml::Property(*feedback->opacity, Rml::Unit::NUMBER));
        }
    }
  }

  // Authored horizontal sliders are RmlUi range inputs bound by their `param`
  // attribute, as in the source skin's parameter binding. The input router
  // owns their drags (writing the host parameter), so RmlUi never moves the
  // thumb itself: publish the parameter range and value back into the input
  // so the thumb follows the parameter, whether it changed by drag, preset,
  // or host automation.
  void sync_range_feedback() {
    for (auto* range : ranges_) {
      if (!range) continue;
      const auto parameter = range->GetAttribute<Rml::String>("param", "");
      const auto* description = nodal_parameter_description(parameter);
      if (!description) continue;
      const auto set_if_changed = [range](const char* name, int value) {
        if (range->GetAttribute<int>(name, value + 1) != value ||
            !range->HasAttribute(name))
          range->SetAttribute(name, value);
      };
      set_if_changed("min", description->minimum);
      set_if_changed("max", description->maximum);
      set_if_changed("step", 1);
      if (const auto value = access_.rml_read_visual_parameter(parameter))
        set_if_changed("value", *value);
    }
  }

  pulp::view::rmlui::Status dirty_fields(
      std::string_view model, const std::vector<std::string> &fields) {
    for (const auto &field : fields) {
      const auto status = backend_.dirty_model(model, field);
      if (status != pulp::view::rmlui::Status::ok) return status;
    }
    return pulp::view::rmlui::Status::ok;
  }

public:
  // The patch manager runs its pending database work, list activation and
  // probe on the host's frame clock, not only when a frame paints: a database
  // that finished loading must reach the trees without a mouse event. Returns
  // whether the page changed anything that needs a frame.
  bool tick_patch_manager() {
    // Settings opens and closes on the same clock, outside any RmlUi event
    const bool settings_changed = settings_ && !script_failed() && settings_->tick();
    if (!patch_manager_page_ || script_failed()) return settings_changed;
    const bool dom_changed = patch_manager_page_->tick(Rml::GetSystemInterface()->GetElapsedTime()) || settings_changed;
    if (patch_manager_page_->model_generation() == last_patch_manager_generation_)
      return dom_changed;
    last_patch_manager_generation_ = patch_manager_page_->model_generation();
    (void)dirty_fields("patchmanager", patch_fields_);
    return true;
  }

  // Present a menu of the editor in the document, at a point in view
  // coordinates. False when the document has no patch manager page.
  bool open_menu(const NodalMenuModel& menu, float x, float y,
                 std::function<void(const NodalMenuAction&)> run) {
    return patch_manager_page_ && patch_manager_page_->open_menu(menu, x, y, std::move(run));
  }

  bool take_patch_manager_probe_click(NodalRmlPatchManagerPage::ProbeClick& click) {
    return patch_manager_page_ && patch_manager_page_->take_probe_click(click);
  }

  // The product's Settings window, when the document has one.
  bool settings_open() const { return settings_ && settings_->is_open(); }
  void close_settings() {
    if (settings_) settings_->request_close();
  }

private:
  // The product's patch manager page takes over the shared template's trees,
  // list, inputs and model once the document holding #patchmanager loaded.
  void attach_patch_manager_page() {
    if (!context_) return;
    for (int i = 0; i < context_->GetNumDocuments(); ++i) {
      auto* document = context_->GetDocument(i);
      auto* root = document ? document->GetElementById("patchmanager") : nullptr;
      if (!root) continue;
      patch_manager_page_ = access_.rml_patch_manager_page(root);
      if (model_) model_->set_patch_manager_page(patch_manager_page_.get());
      last_patch_manager_generation_ = 0;
      return;
    }
  }

  // The product's Settings window lives in the skin document (the one just
  // loaded), as the original's lives in its editor's root element.
  void attach_settings() {
    if (!context_ || context_->GetNumDocuments() == 0) return;
    settings_ = access_.rml_settings_host(context_->GetDocument(context_->GetNumDocuments() - 1));
  }

  void register_extensions() {
    registration_ready_ = true;
    for (auto property : nodal_rml_custom_properties())
      registration_ready_ =
          backend_.register_custom_property(std::move(property)) ==
              pulp::view::rmlui::Status::ok &&
          registration_ready_;
    for (auto instancer : nodal_rml_element_instancers())
      registration_ready_ =
          backend_.register_element_instancer(std::move(instancer)) ==
              pulp::view::rmlui::Status::ok &&
          registration_ready_;
  }

  NodalRmlExtensionHost extension_host_;
  pulp::view::rmlui::Backend backend_;
  NodalRmlHostAccess &access_;
  NodalRmlLabels labels_;
  pulp::view::rmlui::AssetProvider& assets_;
  NodalRmlLuaLifecycle* lua_lifecycle_;
  Rml::Context* context_ = nullptr;
  std::unique_ptr<NodalRmlPatchManagerPage> patch_manager_page_;
  std::unique_ptr<NodalRmlSettingsHost> settings_;
  uint64_t last_patch_manager_generation_ = 0;
  bool registration_ready_ = true;
  std::shared_ptr<NodalRmlModelHost> model_;
  std::vector<std::string> bound_fields_;
  std::vector<std::string> patch_fields_;
  std::vector<Rml::Element*> knobs_;
  std::vector<Rml::Element*> buttons_;
  std::vector<Rml::Element*> ranges_;
  std::vector<NodalRmlParameterOverlays::Component> overlay_components_;
  NodalRmlParameterOverlays overlays_;
  bool feedback_dirty_ = false;
  uint64_t last_model_generation_ = 0;
};

} // namespace pulp_importer_native_nodal
