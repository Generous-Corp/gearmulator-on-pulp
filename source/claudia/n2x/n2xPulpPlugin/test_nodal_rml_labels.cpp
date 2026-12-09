#include "nodal_rml_backend_view.hpp"
#include <cstdio>
#include <cstdlib>

using namespace pulp_importer_native_nodal;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "labels fail %d: %s\n", __LINE__, #x); return 1; } } while (false)
struct Access final : NodalRmlHostAccess {
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override { return {}; }
  NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
  bool rml_write_lfo2_dest(int) override { return false; }
  bool rml_select_row(uint32_t, bool) override { return false; }
  bool rml_step_preset(bool) override { return false; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return {}; }
  void rml_deselect() override {}
  uint64_t rml_model_generation() const override { return generation; }
  uint64_t rml_focus_begin() override { return activity.begin(); }
  void rml_focus_end() override { activity.end(); }
  std::optional<NodalFocusActivity> rml_poll_focus_activity() override { return activity.queue.pop(); }
  NodalFocusTransport activity;

  NodalRmlDisplayState rml_display_state() const override { ++reads; return display; }
  std::optional<int> rml_read_parameter(std::string_view parameter) const override {
    ++parameter_reads;
    if (parameter == "Cutoff") return 100;
    return (parameter == "O2PitchFine" || parameter == "O2PitchFineSens") ? std::optional<int>{value} : std::nullopt;
  }
  std::string_view rml_display_parameter(std::string_view parameter) const override {
    return mapped && parameter == "O2PitchFine" ? "O2PitchFineSens" : parameter;
  }
  bool mapped = false;
  uint64_t generation = 0;
  mutable int reads = 0;
  mutable int parameter_reads = 0;
  int value = 64;
  NodalRmlDisplayState display;
};
int main() {
  using namespace pulp::view::rmlui;
  Headless headless;
  headless.add_asset("labels.rml", "<rml><body style='width:320px;height:200px;'>"
      "<div id='PatchName'>666</div><div id='VersionNumber'>1.3.2.13</div>"
      "<combo id='RomSelector'><combotext>rom.bin</combotext></combo>"
      "<div id='FocusedParameterName'>Osc</div><div id='FocusedParameterValue'>-42</div>"
      "<div id='FocusedParameterTooltip' offsetY='25' style='height:20px;'></div>"
      "<knob id='detune' param='O2PitchFine' style='position:absolute;left:50px;top:160px;width:40px;height:30px;'/><knob id='sens' param='O2PitchSens' style='position:absolute;left:100px;top:160px;width:40px;height:30px;'/><div id='panelA' style='display:none;'><button id='bA' param='Lfo2Dest' valueOn='6' style='position:absolute;left:10px;top:10px;width:30px;height:20px;'/></div><div id='panelB'><button id='bB1' param='Lfo2Dest' valueOn='4' style='position:absolute;left:10px;top:40px;width:30px;height:20px;'/><button id='bB2' param='Lfo2Dest' valueOn='3' style='position:absolute;left:10px;top:70px;width:30px;height:20px;'/></div><knob param='Cutoff'/></body></rml>");
  Access access;
  NodalRmlBackendView view(headless, headless, headless, nullptr, access);
  CHECK(view.open(320, 200, "labels.rml") == Status::ok);
  view.render();
  auto* document = Rml::GetContext(0)->GetDocument(0);
  const auto text = [&](const char* id) { return document->GetElementById(id)->GetInnerRML(); };
  CHECK(text("PatchName") == "---");
  CHECK(text("VersionNumber").empty());
  CHECK(text("FocusedParameterName").empty());
  CHECK(text("FocusedParameterValue").empty());
  CHECK(document->GetElementById("RomSelector")->QuerySelector("combotext")->GetInnerRML() == "&lt;No ROM found&gt;");
  CHECK(document->GetElementById("RomSelector")->GetProperty(Rml::PropertyId::PointerEvents)->Get<Rml::Style::PointerEvents>() == Rml::Style::PointerEvents::None);
  const int initial_reads = access.reads;
  for (int frame = 0; frame < 600; ++frame) CHECK(!view.advance_labels(1.0f / 60));
  CHECK(access.reads == initial_reads);
  access.display = {"ABCDE", "A<&>.bin", "1<&>2"};
  ++access.generation;
  CHECK(view.advance_labels(0));
  CHECK(text("PatchName") == "ABC");
  CHECK(text("VersionNumber") == "1&lt;&amp;&gt;2");
  CHECK(document->GetElementById("VersionNumber")->GetNumChildren() == 1);
  CHECK(view.advance_labels(1));
  CHECK(text("PatchName") == "BCD");
  CHECK(view.advance_labels(.5f));
  CHECK(text("PatchName") == "CDE");
  CHECK(!view.advance_labels(.5f));
  CHECK(view.advance_labels(1));
  CHECK(text("PatchName") == "ABC");
  CHECK(NodalRmlLabels::substring("A.BCD", 0, 3) == "A.BC");
  CHECK(NodalRmlLabels::substring("A.BCD", 1, 3) == ".BCD");
  access.display.patch_name = "A B";
  ++access.generation;
  CHECK(view.advance_labels(0));
  CHECK(text("PatchName") == "A!B");
  auto* knob = document->GetElementById("detune");
  knob->DispatchEvent("mouseover", {});
  CHECK(text("FocusedParameterName") == "O2PitchFine");
  CHECK(text("FocusedParameterValue") == "0");
  auto* tooltip = document->GetElementById("FocusedParameterTooltip");
  CHECK(tooltip->GetInnerRML() == "0");
  CHECK(tooltip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Visible);
  CHECK(tooltip->GetProperty(Rml::PropertyId::PointerEvents)->Get<Rml::Style::PointerEvents>() == Rml::Style::PointerEvents::None);
  const float tooltip_width = static_cast<float>(Rml::ElementUtilities::GetStringWidth(tooltip, "0")) + 8;
  CHECK(tooltip->GetProperty(Rml::PropertyId::Left)->Get<float>() == 70 - tooltip_width * .5f);
  CHECK(tooltip->GetProperty(Rml::PropertyId::Top)->Get<float>() == 180);

  CHECK(text("PatchName") == "A!B"); // Nodal disables LCD value overrides.
  access.value = 0;
  ++access.generation;
  knob->DispatchEvent("change", {});
  view.advance_labels(0);
  CHECK(text("FocusedParameterValue") == "-64");
  access.mapped = true;
  access.value = -128;
  ++access.generation;
  knob->DispatchEvent("change", {});
  view.advance_labels(0);
  CHECK(text("FocusedParameterName") == "O2PitchFineSens");
  CHECK(text("FocusedParameterValue") == "-128");
  CHECK(!view.advance_labels(1));
  CHECK(view.advance_labels(.5f));
  CHECK(text("FocusedParameterName").empty());
  CHECK(text("FocusedParameterValue").empty());
  CHECK(tooltip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Hidden);
  document->GetElementById("FocusedParameterTooltip")->SetAttribute("displayTime", 500);
  knob->DispatchEvent("mouseover", {});
  CHECK(text("FocusedParameterValue") == "-128");
  CHECK(!view.advance_labels(.25f));
  CHECK(view.advance_labels(.25f));
  CHECK(text("FocusedParameterValue").empty());
  // A routed drag refreshes the footer despite never dispatching an RmlUi
  // mousedown/drag event. Total drag duration exceeds its display timeout.
  document->GetElementById("FocusedParameterTooltip")->SetAttribute("displayTime", 0);
  knob->DispatchEvent("mouseover", {});
  const int parameter_reads_before_drag = access.parameter_reads;
  for (int motion = 0; motion < 8; ++motion) {
    view.routed_pointer_activity(true);
    CHECK(!view.advance_labels(.4f));
    CHECK(!text("FocusedParameterValue").empty());
  }
  CHECK(access.parameter_reads == parameter_reads_before_drag);
  view.routed_pointer_activity(false);
  CHECK(!view.advance_labels(1));
  CHECK(view.advance_labels(.5f));
  CHECK(text("FocusedParameterValue").empty());
  document->SetProperty("transform", "scale(0.5)");
  Rml::GetContext(0)->Update();
  knob->DispatchEvent("mouseover", {});
  CHECK(tooltip->GetProperty(Rml::PropertyId::Left)->Get<float>() ==
      70 - (static_cast<float>(Rml::ElementUtilities::GetStringWidth(tooltip, "-128")) + 8) * .5f);
  CHECK(tooltip->GetProperty(Rml::PropertyId::Top)->Get<float>() == 180);
  knob->SetProperty(Rml::PropertyId::Display, Rml::Style::Display::None);
  Rml::GetContext(0)->Update();
  knob->DispatchEvent("mouseover", {});
  CHECK(tooltip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Hidden);
  CHECK(view.advance_labels(1.5f));
  const auto idle_reads = access.reads;
  for (int frame = 0; frame < 600; ++frame) CHECK(!view.advance_labels(1.0f / 60));
  CHECK(access.reads == idle_reads);
  access.mapped = false;
  const auto detune_index = static_cast<uint16_t>(nodal_parameter_description("O2PitchFine") - nodal_parameter_texts);
  const auto cutoff_index = static_cast<uint16_t>(nodal_parameter_description("Cutoff") - nodal_parameter_texts);
  access.activity.publish(detune_index, 32, 0, NodalFocusOrigin::Host);
  CHECK(view.advance_labels(0));
  CHECK(text("FocusedParameterValue") == "-32");
  CHECK(!view.advance_labels(1));
  access.activity.publish(cutoff_index, 77, 0, NodalFocusOrigin::Midi);
  CHECK(!view.advance_labels(0)); // equal Medium keeps selected parameter
  CHECK(text("FocusedParameterName") == "O2PitchFine");
  CHECK(!view.advance_labels(1)); // but restarts expiry
  CHECK(view.advance_labels(.5f));
  access.value = 64;
  knob->DispatchEvent("mouseover", {});
  access.activity.publish(cutoff_index, 66, 0, NodalFocusOrigin::Host);
  CHECK(!view.advance_labels(1)); // lower priority cannot refresh UI timeout
  CHECK(text("FocusedParameterName") == "O2PitchFine");
  CHECK(view.advance_labels(.5f));
  access.activity.publish(cutoff_index, 66, 1, NodalFocusOrigin::Midi);
  CHECK(!view.advance_labels(0)); // stale part
  CHECK(text("FocusedParameterName").empty());
  access.activity.publish(cutoff_index, 66, 0, NodalFocusOrigin::Preset);
  CHECK(!view.advance_labels(0));
  // A host/MIDI change of a VM Map sensitivity parameter never shows (the source
  // leaves it unbound); a Ui change of the same parameter does.
  const auto sens_index = static_cast<uint16_t>(nodal_parameter_description("O2PitchSens") - nodal_parameter_texts);
  access.activity.publish(sens_index, 12, 0, NodalFocusOrigin::Host);
  CHECK(!view.advance_labels(0));
  CHECK(text("FocusedParameterName").empty());
  access.activity.publish(sens_index, 12, 0, NodalFocusOrigin::Midi);
  CHECK(!view.advance_labels(0));
  CHECK(text("FocusedParameterName").empty());
  access.activity.publish(sens_index, 12, 0, NodalFocusOrigin::Ui);
  CHECK(view.advance_labels(0));
  CHECK(text("FocusedParameterName") == "O2PitchSens");
  CHECK(!nodal_parameter_text("unknown", 0));
  CHECK(!nodal_parameter_text("O2PitchFine", 128));
  CHECK(nodal_parameter_text("O2PitchSens", -128)->second == "-128");
  // Several controls can bind one parameter (the Arp and LFO2 panels both bind
  // Lfo2Dest). The tooltip goes under the visible control whose option is the
  // new value, not the first match.
  {
    const auto lfo2_index = static_cast<uint16_t>(nodal_parameter_description("Lfo2Dest") - nodal_parameter_texts);
    auto* tip = document->GetElementById("FocusedParameterTooltip");
    auto* chosen = document->GetElementById("bB2");
    access.activity.publish(lfo2_index, 3, 0, NodalFocusOrigin::Ui);
    CHECK(view.advance_labels(0));
    CHECK(tip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Visible);
    CHECK(tip->GetProperty(Rml::PropertyId::Top)->Get<float>() ==
          chosen->GetAbsoluteTop() + chosen->GetBox().GetSize().y + 25);
    // A change whose only matching control is still hidden shows once the
    // document reveals it (the panel swap lands a frame after the parameter).
    CHECK(view.advance_labels(2.0f));  // let the previous focus expire
    access.activity.publish(lfo2_index, 6, 0, NodalFocusOrigin::Ui);
    view.advance_labels(0);
    CHECK(tip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Hidden);
    auto* panel_a = document->GetElementById("panelA");
    panel_a->SetProperty(Rml::PropertyId::Display, Rml::Style::Display::Block);
    Rml::GetContext(0)->Update();
    CHECK(view.advance_labels(0));
    CHECK(tip->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Visible);
    auto* revealed = document->GetElementById("bA");
    CHECK(tip->GetProperty(Rml::PropertyId::Top)->Get<float>() ==
          revealed->GetAbsoluteTop() + revealed->GetBox().GetSize().y + 25);
  }
  // Lua can close its document independently of BackendView::close().
  // Observer pointers expire after RmlUi applies deferred document removal.
  document->Close();
  Rml::GetContext(0)->Update();
  CHECK(!view.advance_labels(1));
  view.close();
  CHECK(!view.advance_labels(1));
  CHECK(view.open(320, 200, "labels.rml") == Status::ok);
  view.close();
  std::puts("NODAL_RML_LABELS_PASS runtime DOM, escaping, LCD, focus, idle, reopen");
}
