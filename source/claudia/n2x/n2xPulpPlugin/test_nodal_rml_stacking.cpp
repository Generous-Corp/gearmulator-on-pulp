// Asserts the production Nodal document's effective stacking in a live RmlUi
// context, and that loading it produces no dropped CSS declarations.
//
// A declaration RmlUi cannot parse (for example one carrying `!important`) is
// logged as a syntax error and silently discarded; a text check on the rule
// cannot tell. This test therefore reads the computed z-index of the real
// elements and fails on any declaration RmlUi dropped while the production
// document loads. With an SDK that provides the backend log sink
// (PULP_RMLUI_HAS_LOG_SINK) the count comes from the backend's per-load
// diagnostics and messages from its sink; older SDKs fall back to capturing
// RmlUi's output on the standard streams. A negative control loads the old
// `!important` form into the same context and shows it yields the default
// (auto) z-index and is caught by the same detector.

#include "nodal_rml_production.hpp"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/ElementDocument.h>
#include <pulp/canvas/recording_canvas.hpp>

#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace pulp_importer_native_nodal;

namespace {

#if !defined(PULP_RMLUI_HAS_LOG_SINK)
// Fallback for SDKs without the backend log sink. RmlUi's backend
// re-initialises the library each time the document is reopened (every page
// change), which reinstalls RmlUi's default system interface, so a custom
// LogMessage hook would only see the first load. The default interface writes
// to the process's standard streams, so capture those around each load.
class LogCapture {
 public:
  LogCapture() {
    std::fflush(stdout);
    std::fflush(stderr);
    char path[] = "/tmp/nodal-rml-stacking-log-XXXXXX";
    fd_ = mkstemp(path);
    path_ = path;
    saved_out_ = dup(STDOUT_FILENO);
    saved_err_ = dup(STDERR_FILENO);
    dup2(fd_, STDOUT_FILENO);
    dup2(fd_, STDERR_FILENO);
  }
  // Restores the streams and returns everything written meanwhile.
  std::string finish() {
    std::fflush(stdout);
    std::fflush(stderr);
    dup2(saved_out_, STDOUT_FILENO);
    dup2(saved_err_, STDERR_FILENO);
    close(saved_out_);
    close(saved_err_);
    std::string text;
    lseek(fd_, 0, SEEK_SET);
    char buffer[4096];
    for (ssize_t n; (n = read(fd_, buffer, sizeof buffer)) > 0;) text.append(buffer, n);
    close(fd_);
    unlink(path_.c_str());
    return text;
  }

 private:
  int fd_ = -1, saved_out_ = -1, saved_err_ = -1;
  std::string path_;
};

#endif

int syntax_errors(const std::string& log, bool print) {
  int count = 0;
  std::size_t pos = 0;
  const std::string needle = "Syntax error parsing property declaration";
  while ((pos = log.find(needle, pos)) != std::string::npos) {
    ++count;
    const auto end = log.find('\n', pos);
    if (print) std::fprintf(stderr, "  RmlUi: %s\n", log.substr(pos, end - pos).c_str());
    pos += needle.size();
  }
  return count;
}

class Access final : public NodalRmlHostAccess {
 public:
  NodalProductModelSnapshot snapshot{};
  uint8_t page = 0;
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override { return snapshot; }
  NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
  bool rml_write_lfo2_dest(int) override { return true; }
  std::optional<int> rml_read_parameter(std::string_view) const override { return 0; }
  bool rml_write_parameter(std::string_view, int) override { return true; }
  bool rml_select_row(uint32_t, bool) override { return true; }
  bool rml_step_preset(bool) override { return true; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return {}; }
  void rml_deselect() override {}
  uint8_t rml_page() const override { return page; }
  bool rml_select_page(uint8_t value) override {
    page = value;
    return value < 3;
  }
};

int failures = 0;

void check(bool ok, const std::string& what) {
  if (!ok) {
    std::fprintf(stderr, "NODAL_RML_STACKING_FAIL %s\n", what.c_str());
    ++failures;
  }
}

// Computed z-index: nullopt for `auto`.
std::optional<float> z_index(Rml::Element* element) {
  const auto z = element->GetComputedValues().z_index();
  if (z.type == Rml::Style::NumberAuto::Auto) return std::nullopt;
  return z.value;
}

std::string describe(std::optional<float> z) {
  return z ? std::to_string(static_cast<int>(*z)) : std::string("auto");
}

void expect_z(Rml::ElementDocument* document, const char* id, float expected,
              const char* context) {
  auto* element = document->GetElementById(id);
  if (!element) {
    check(false, std::string(context) + " missing #" + id);
    return;
  }
  const auto actual = z_index(element);
  check(actual && *actual == expected,
        std::string(context) + " #" + id + " z-index=" + describe(actual) +
            " expected=" + std::to_string(static_cast<int>(expected)));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <bundle Resources/rml>\n", argv[0]);
    return 2;
  }
  setenv("PULP_NODAL_RML_ROOT", argv[1], 1);
  std::string production_log;  // RmlUi messages seen while loading
  // Declared before the view so a sink capturing them never outlives them.
  [[maybe_unused]] std::string control_log;
  int dropped_declarations = 0;

  constexpr std::uint32_t kWidth = 840, kHeight = 442;
  const float scale = std::min(kWidth / 2275.0f, kHeight / 1197.0f);
  Access access;
#if !defined(PULP_RMLUI_HAS_LOG_SINK)
  LogCapture capture;
#endif
  auto view = make_nodal_rml_view(access, kWidth, kHeight);
  auto* editor = dynamic_cast<NodalRmlView*>(view.get());
#if defined(PULP_RMLUI_HAS_LOG_SINK)
  if (editor) {
    // The first document load ran inside the constructor; its diagnostics
    // are still the backend's latest. The sink sees every later load.
    dropped_declarations += static_cast<int>(
        editor->backend_view().last_load_diagnostics().dropped_declarations);
    editor->backend_view().set_log_sink([&](const pulp::view::rmlui::LogMessage& message) {
      production_log.append(message.text).push_back('\n');
    });
  }
#else
  production_log = capture.finish();
  dropped_declarations += syntax_errors(production_log, false);
#endif
  if (!editor || !editor->document_open()) {
    std::fprintf(stderr, "NODAL_RML_STACKING_FAIL production view did not open\n");
    return 1;
  }
  pulp::canvas::RecordingCanvas canvas;
  const char* pages[] = {"page_1_main", "page_2_browser", "page_3_perf"};
  const char* body_children[] = {"button_store", "VMMAP", "MasterVolume", "PatchName",
                                 "VersionNumber", "RomSelector", "FocusedParameterTooltip"};
  for (uint8_t page = 0; page != 3; ++page) {
    access.page = page;
#if defined(PULP_RMLUI_HAS_LOG_SINK)
    editor->paint(canvas);  // reopens the document for the active page
    editor->paint(canvas);
    if (page != 0)  // page 0 was the constructor's load, counted above
      dropped_declarations += static_cast<int>(
          editor->backend_view().last_load_diagnostics().dropped_declarations);
#else
    LogCapture page_capture;
    editor->paint(canvas);  // reopens the document for the active page
    editor->paint(canvas);
    const auto page_log = page_capture.finish();
    production_log += page_log;
    dropped_declarations += syntax_errors(page_log, false);
#endif
    auto* document = Rml::GetContext(0)->GetDocument(0);
    if (!document) {
      std::fprintf(stderr, "NODAL_RML_STACKING_FAIL page=%u has no document\n", page);
      return 1;
    }
    const std::string context = "page=" + std::to_string(page);
    expect_z(document, "bg", -1.0f, context.c_str());
    expect_z(document, pages[page], 0.0f, context.c_str());
    for (const auto* id : body_children) expect_z(document, id, 1.0f, context.c_str());
    // Hit order: a footer control's centre must resolve to the control (or
    // one of its children), never to the background or a page root.
    for (const auto* id : {"button_store", "VMMAP", "button_2_browser"}) {
      auto* control = document->GetElementById(id);
      if (!control) continue;
      const auto origin = control->GetAbsoluteOffset(Rml::BoxArea::Border);
      const auto size = control->GetBox().GetSize(Rml::BoxArea::Border);
      const Rml::Vector2f point{(origin.x + size.x * 0.5f) * scale,
                                (origin.y + size.y * 0.5f) * scale};
      auto* hit = Rml::GetContext(0)->GetElementAtPoint(point);
      bool inside = false;
      for (auto* node = hit; node; node = node->GetParentNode()) inside |= node == control;
      check(inside, context + " hit at #" + id + " resolved to #" +
                        (hit ? hit->GetId() : std::string("null")));
    }
  }

  // Combo popups are appended to the body; the skin's .menubox layer must
  // stay above every body child.
  {
    access.page = 2;
    editor->paint(canvas);
    auto* document = Rml::GetContext(0)->GetDocument(0);
    Rml::ElementList combos;
    document->GetElementsByTagName(combos, "combo");
    Rml::Element* popup = nullptr;
    for (auto* combo : combos) {
      if (!combo->IsVisible(true) || !combo->HasAttribute("param")) continue;
      combo->DispatchEvent(Rml::EventId::Click, {});
      editor->paint(canvas);
      Rml::ElementList menus;
      document->QuerySelectorAll(menus, ".menubox");
      for (auto* menu : menus)
        if (menu->IsVisible(true)) popup = menu;
      if (popup) break;
    }
    check(popup != nullptr, "no combo popup opened on the performance page");
    if (popup) {
      const auto z = z_index(popup);
      check(z && *z > 1.0f, "combo popup z-index=" + describe(z) + " is not above body children");
    }
  }

  (void)syntax_errors(production_log, true);  // print what RmlUi reported
  check(dropped_declarations == 0,
        std::to_string(dropped_declarations) +
            " CSS declaration(s) were dropped while loading the production document");

  // Negative control: the old `!important` declarations are rejected by
  // RmlUi (default z-index) and the same detector reports them; the same
  // rule without `!important` takes effect.
#if defined(PULP_RMLUI_HAS_LOG_SINK)
  editor->backend_view().set_log_sink([&](const pulp::view::rmlui::LogMessage& message) {
    control_log.append(message.text).push_back('\n');
  });
#else
  LogCapture control_capture;
#endif
  auto* control = Rml::GetContext(0)->LoadDocumentFromMemory(
      "<rml><head><style>"
      "body > * { z-index: 100 !important; } body > #plain { z-index: 7; }"
      "</style></head><body>"
      "<div id='important' style='position: absolute;'/>"
      "<div id='plain' style='position: absolute;'/>"
      "</body></rml>");
  if (control) control->UpdateDocument();
#if !defined(PULP_RMLUI_HAS_LOG_SINK)
  control_log = control_capture.finish();
#endif
  check(control != nullptr, "control document did not load");
  if (control) {
    const auto important = z_index(control->GetElementById("important"));
    const auto plain = z_index(control->GetElementById("plain"));
    check(!important, "control: '!important' declaration took effect (z-index=" +
                          describe(important) + "); this RmlUi now supports it");
    check(plain && *plain == 7.0f, "control: plain declaration z-index=" + describe(plain));
    check(syntax_errors(control_log, false) > 0,
          "control: dropped '!important' declaration was not reported, so the "
          "production check above cannot see one either");
    control->Close();
  }

  if (failures) {
    std::fprintf(stderr, "NODAL_RML_STACKING_FAIL %d check(s)\n", failures);
    return 1;
  }
#if defined(PULP_RMLUI_HAS_LOG_SINK)
  editor->backend_view().set_log_sink({});
  std::printf("NODAL_RML_STACKING_PASS pages=3 dropped_declarations=0 control_detected=1 "
              "via=backend_log_sink\n");
#else
  std::printf("NODAL_RML_STACKING_PASS pages=3 dropped_declarations=0 control_detected=1 "
              "via=stdio_capture\n");
#endif
  return 0;
}
