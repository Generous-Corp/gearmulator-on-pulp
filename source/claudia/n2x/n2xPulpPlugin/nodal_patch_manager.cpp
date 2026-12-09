#include "nodal_patch_manager.hpp"
#include "nodal_region_clipboard.hpp"
#include "nodal_pm_register.hpp"
#include "nodal_dialogs.hpp"

#include "part_button.h"
#include "patchmanager_ui_rml.h"
#include "rml_menu.h"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>

#include "baseLib/filesystem.h"
#include "n2xJucePlugin/n2xPatchDbLogic.h"
#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xstate.h"
#include "n2xJucePlugin/n2xFileType.h"
#include "jucePluginLib/patchmanager/state.h"
#include "synthLib/sysexToMidi.h"

#include <dlfcn.h>

#include <cstdlib>
#include <chrono>
#include <filesystem>

#include <pulp/platform/clipboard.hpp>
#include <functional>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace pulp_importer_native_nodal {

namespace {

using GroupType = pulpPatchManagerUi::GroupType;
using TagType = pluginLib::patchDB::TagType;

// n2xPatchManager.cpp: Favourites, MIDI Banks, User, Data Sources, no Factory (spec 3)
pulpPatchManagerUi::PatchManagerUiRml::Config nodal_ui_config() {
  pulpPatchManagerUi::PatchManagerUiRml::Config config;
  config.groupTypes = {GroupType::Favourites, GroupType::MidiBanks, GroupType::LocalStorage,
                       GroupType::DataSources};
  config.tagGroups = {{TagType::CustomA, "Patch Type"}};
  return config;
}

// Opt-in test seam, the counterpart of the original's MCP DOM tools: with
// PULP_GUI_PROBE_PM=<dir>, the page writes what its trees, list and model show
// to <dir>/dom.json and runs the commands appended to <dir>/commands
// ("click <selector>[|button[|modifiers]]", "clicknode <tree>|<text>[|modifiers]",
// "clickrow <index>[|modifiers]", "rclicknode <tree>|<text>", "rclickrow <index>",
// "clickmenu <label>", "hovermenu <label>", "text <utf8>", "key <id>[|modifiers]"),
// injected into this page's RmlUi context. Nothing is read or written without it.
class NodalPatchManagerProbe {
 public:
  explicit NodalPatchManagerProbe(Rml::Element* root) : root_(root) {
    if (const auto* dir = std::getenv("PULP_GUI_PROBE_PM"); dir && *dir) {
      dir_ = dir;
      // as the original's MCP set_headless_dialogs: dialogs are recorded and answered by command
      dialogs::set_headless(true);
    }
  }

  bool take_click(NodalRmlPatchManagerPage::ProbeClick& c) {
    if (clicks_.empty()) return false;
    c = clicks_.front();
    clicks_.erase(clicks_.begin());
    return true;
  }

  // what the device holds for the current part against what the patch manager selected for it
  std::function<std::pair<std::string, std::string>()> device_hashes;
  std::function<uint32_t()> current_part;  // the part the editor edits

  void tick(double now, const pulpPatchManagerUi::DataModel& model) {
    if (dir_.empty() || now < next_) return;
    next_ = now + 0.1;
    run_commands();
    write_snapshot(model);
  }

 private:
  // jucePluginEditorLib/mcpDomTools.cpp getTextContent: children's texts concatenated, else the
  // element's own text without tags, trimmed
  static std::string text_of(Rml::Element* e) {
    std::string result;
    for (int i = 0; i < e->GetNumChildren(true); ++i) {
      auto* child = e->GetChild(i);
      if (child && child->GetTagName() != "#text") result += text_of(child);
    }
    if (!result.empty()) return result;
    std::string text;
    bool in_tag = false;
    for (const char c : e->GetInnerRML()) {
      if (c == '<') in_tag = true;
      else if (c == '>') in_tag = false;
      else if (!in_tag) text += c;
    }
    const auto start = text.find_first_not_of(" \t\n\r");
    if (start == std::string::npos) return {};
    const auto end = text.find_last_not_of(" \t\n\r");
    return text.substr(start, end - start + 1);
  }

  static std::string json(const std::string& v) {
    std::string r = "\"";
    for (const char c : v) {
      if (c == '"' || c == '\\') { r += '\\'; r += c; }
      else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); r += b; }
      else r += c;
    }
    return r + "\"";
  }

  static bool shown(Rml::Element* e) {
    for (auto* p = e; p; p = p->GetParentNode())
      if (p->GetComputedValues().display() == Rml::Style::Display::None) return false;
    return true;
  }

  // a node filtered out by a search is display:none itself; a hidden page hides its ancestors
  static bool filtered(Rml::Element* e) {
    const auto* p = e->GetLocalProperty(Rml::PropertyId::Display);
    return p && p->Get<Rml::Style::Display>() == Rml::Style::Display::None;
  }

  // border box in document coordinates (the authored 2275x1197 space the editor fits into its view)
  static std::string box_of(Rml::Element* e) {
    const auto p = e->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto s = e->GetBox().GetSize(Rml::BoxArea::Border);
    return "[" + std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(s.x) + "," +
           std::to_string(s.y) + "]";
  }

  // the shown entries of a tree or list, in order; a grid keeps them in column divs
  static std::vector<Rml::Element*> entries(Rml::Element* container, const std::string& tag) {
    std::vector<Rml::Element*> out;
    for (int i = 0; container && i < container->GetNumChildren(); ++i) {
      auto* n = container->GetChild(i);
      if (n->GetAttribute<Rml::String>("data-pm", "") == "column") {
        for (int j = 0; j < n->GetNumChildren(); ++j) {
          auto* e = n->GetChild(j);
          if (e->GetTagName() == tag && e->GetAttribute<Rml::String>("data-pm", "") == "1" && !filtered(e)) out.push_back(e);
        }
        continue;
      }
      if (n->GetTagName() != tag || n->GetAttribute<Rml::String>("data-pm", "") != "1" || filtered(n)) continue;
      out.push_back(n);
    }
    return out;
  }

  std::string nodes(const char* id, const char* tag) const {
    std::string out = "[";
    auto* container = root_->GetOwnerDocument()->GetElementById(id);
    bool first = true;
    for (auto* n : entries(container, tag)) {
      out += std::string(first ? "" : ",") + "{\"text\":" + json(text_of(n)) +
             ",\"selected\":" + (n->IsPseudoClassSet("selected") ? "true" : "false") +
             ",\"opened\":" + (n->IsPseudoClassSet("opened") ? "true" : "false") +
             ",\"closed\":" + (n->IsPseudoClassSet("closed") ? "true" : "false") +
             ",\"box\":" + box_of(n) + "}";
      first = false;
    }
    return out + "]";
  }

  // open menus in document order, as the original's .menubox .menuitem
  std::vector<Rml::Element*> menu_boxes() const {
    std::vector<Rml::Element*> boxes;
    auto* doc = root_->GetOwnerDocument();
    for (int i = 0; doc && i < doc->GetNumChildren(); ++i)
      if (doc->GetChild(i)->IsClassSet("menubox")) boxes.push_back(doc->GetChild(i));
    return boxes;
  }
  static void menu_items(Rml::Element* e, std::vector<Rml::Element*>& out) {
    for (int i = 0; i < e->GetNumChildren(); ++i) {
      auto* c = e->GetChild(i);
      if (c->IsClassSet("menuitem")) out.push_back(c);
      else menu_items(c, out);
    }
  }
  std::string menus() const {
    std::string out = "[";
    bool firstBox = true;
    for (auto* box : menu_boxes()) {
      std::vector<Rml::Element*> items;
      menu_items(box, items);
      out += std::string(firstBox ? "" : ",") + "[";
      firstBox = false;
      bool first = true;
      for (auto* it : items) {
        out += std::string(first ? "" : ",") + "{\"text\":" + json(text_of(it)) +
               ",\"checked\":" + (it->IsPseudoClassSet("checked") ? "true" : "false") +
               ",\"disabled\":" + (it->IsPseudoClassSet("disabled") ? "true" : "false") +
               ",\"submenu\":" + (it->IsPseudoClassSet("submenu") ? "true" : "false") +
               ",\"separator\":" + (it->IsPseudoClassSet("separator") ? "true" : "false") +
               ",\"box\":" + box_of(it) + "}";
        first = false;
      }
      out += "]";
    }
    return out + "]";
  }
  Rml::Element* menu_item(const std::string& label) const {
    // the deepest open menu first: a submenu's entry wins over its parent's
    const auto boxes = menu_boxes();
    for (auto it = boxes.rbegin(); it != boxes.rend(); ++it) {
      std::vector<Rml::Element*> items;
      menu_items(*it, items);
      for (auto* item : items)
        if (text_of(item) == label) return item;
    }
    return nullptr;
  }
  // an open colour picker (the skin's colorpicker template): its colour texts and channel fields
  std::string picker() const {
    auto* doc = root_->GetOwnerDocument();
    auto* box = doc->GetElementById("tus-colorpicker");
    if (!box) return "null";
    const auto text = [&](const char* id) { auto* e = doc->GetElementById(id); return e ? text_of(e) : std::string(); };
    const auto value = [&](const char* id) { auto* e = doc->GetElementById(id); return e ? e->GetAttribute<Rml::String>("value", "") : std::string(); };
    return "{\"old\":" + json(text("textColorValueOld")) + ",\"new\":" + json(text("textColorValueNew")) +
           ",\"r\":" + json(value("textR")) + ",\"g\":" + json(value("textG")) + ",\"b\":" + json(value("textB")) + "}";
  }

  std::string editor() const {
    std::function<Rml::Element*(Rml::Element*)> find = [&](Rml::Element* e) -> Rml::Element* {
      if (e->GetAttribute<Rml::String>("data-pm", "") == "editor") return e;
      for (int i = 0; i < e->GetNumChildren(); ++i)
        if (auto* f = find(e->GetChild(i))) return f;
      return nullptr;
    };
    auto* e = find(root_->GetOwnerDocument());
    return e ? json(e->GetAttribute<Rml::String>("value", "")) : std::string("null");
  }

  void write_snapshot(const pulpPatchManagerUi::DataModel& model) {
    std::string s = "{\"ds\":" + nodes("pm-tree-datasources", "treenode") +
                    ",\"tags\":" + nodes("pm-tree-tags", "treenode") +
                    ",\"rows\":" + nodes("pm-list", "listentry") + ",\"grid\":" + nodes("pm-grid", "listentry") +
                    ",\"model\":{";
    bool first = true;
    for (const auto* f : {"patchName", "patchDatasource", "patchCategories", "patchTags", "status"}) {
      s += std::string(first ? "" : ",") + json(f) + ":" + json(*model.get(f));
      first = false;
    }
    const auto dims = root_->GetContext() ? root_->GetContext()->GetDimensions() : Rml::Vector2i{};
    if (device_hashes) {
      const auto [device, selected] = device_hashes();
      s += "},\"device\":{\"part_hash\":" + json(device) + ",\"selected_hash\":" + json(selected) +
           ",\"part\":" + std::to_string(current_part ? current_part() : 0);
    }
    const auto* hover = root_->GetContext() ? root_->GetContext()->GetHoverElement() : nullptr;
    s += "},\"hover\":" + json(hover ? hover->GetAddress() : std::string()) + ",\"picker\":" + picker() + ",\"computed\":" + (computed_.empty() ? std::string("null") : computed_) + ",\"boxes\":" + (boxes_.empty() ? std::string("null") : boxes_) + ",\"dialogs\":" + dialogs::to_json() + ",\"menus\":" + menus() + ",\"editor\":" + editor() + ",\"layout\":" +
         json(shown(root_->GetOwnerDocument()->GetElementById("pm-layout-grid")) ? "grid" : "list");
    s += ",\"context\":[" + std::to_string(dims.x) + "," + std::to_string(dims.y) + "],\"last_target\":" + json(last_target_) + ",\"last_click\":[" +
         std::to_string(last_click_.x) + "," + std::to_string(last_click_.y) + "]" +
         ",\"page_shown\":" + std::string(shown(root_) ? "true" : "false") +
         ",\"commands_done\":" + std::to_string(done_) + "}";
    if (s == last_) return;
    last_ = s;
    const auto path = (std::filesystem::path(dir_) / "dom.json").string();
    (void)baseLib::filesystem::atomicReplace(path, reinterpret_cast<const uint8_t*>(s.data()), s.size());
  }

  void run_commands() {
    std::ifstream in(std::filesystem::path(dir_) / "commands");
    std::string line;
    size_t index = 0;
    auto* context = root_->GetContext();
    while (context && std::getline(in, line)) {
      if (index++ < done_) continue;
      ++done_;
      const auto space = line.find(' ');
      const auto verb = line.substr(0, space);
      auto arg = space == std::string::npos ? std::string() : line.substr(space + 1);
      std::vector<std::string> parts;
      for (size_t start = 0;;) {
        const auto bar = arg.find('|', start);
        parts.push_back(arg.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
        if (bar == std::string::npos) break;
        start = bar + 1;
      }
      const auto mods = parts.size() > 2 ? std::atoi(parts[2].c_str()) : verb == "clickrow" && parts.size() > 1 ? std::atoi(parts[1].c_str()) : 0;
      Rml::Element* target = nullptr;
      if (verb == "click") {
        target = root_->GetOwnerDocument()->QuerySelector(parts[0]);
      } else if (verb == "clickmenu" || verb == "hovermenu") {
        target = menu_item(arg);
      } else if (verb == "clicknode" || verb == "clickrow" || verb == "rclicknode" || verb == "rclickrow") {
        // clicknode <container id>|<text>: the shown child with that text; clickrow <index>: the index-th shown row
        const bool row_verb = verb == "clickrow" || verb == "rclickrow";
        auto* container = root_->GetOwnerDocument()->GetElementById(row_verb ? "pm-list" : parts[0]);
        const auto row = row_verb ? std::atoi(parts[0].c_str()) : -1;
        int seen = 0;
        const auto tag = container && container->GetTagName() == "list" ? "listentry" : "treenode";
        for (auto* n : entries(container, tag)) {
          if (row_verb ? seen++ == row : text_of(n) == parts[1]) { target = n; break; }
        }
        if (target && !row_verb)
          if (auto* name = pulpPatchManagerUi::rml::helper::findChild(target, "name")) target = name;
      }
      if (verb == "click" || verb == "clicknode" || verb == "clickrow" || verb == "rclicknode" ||
          verb == "rclickrow" || verb == "clickmenu" || verb == "hovermenu") {
        auto* e = target;
        last_target_ = e ? e->GetAddress() : "none: " + line;
        if (!e) continue;
        const auto off = e->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size = e->GetBox().GetSize(Rml::BoxArea::Border);
        const int button = verb == "click" && parts.size() > 1 ? std::atoi(parts[1].c_str()) : 0;
        float x = off.x + size.x * 0.5f, y = off.y + size.y * 0.5f;
        // the document is laid out at its authored size and shown scaled to the view: map layout
        // coordinates to view coordinates with the same fit
        if (auto* ctx = root_->GetContext()) {
          const auto dims = ctx->GetDimensions();
          const auto body = root_->GetOwnerDocument()->GetBox().GetSize(Rml::BoxArea::Border);
          if (body.x > 0 && body.y > 0 && (body.x > dims.x || body.y > dims.y)) {
            const float fit = std::min(dims.x / body.x, dims.y / body.y);
            x *= fit;
            y *= fit;
          }
        }
        if (verb == "hovermenu") {
          context->ProcessMouseMove(static_cast<int>(x), static_cast<int>(y), 0);
        } else if (verb == "rclicknode" || verb == "rclickrow") {
          // as the host delivers a right-click: its context press, through the view
          clicks_.push_back({x, y, true});
          last_click_ = {x, y};
        } else if (button == 0 && mods == 0) {
          // as the host delivers it: the view's pointer handlers, input router first
          clicks_.push_back({x, y});
          last_click_ = {x, y};
        } else {
          context->ProcessMouseMove(static_cast<int>(x), static_cast<int>(y), mods);
          context->ProcessMouseButtonDown(button, mods);
          context->ProcessMouseButtonUp(button, mods);
        }
      } else if (verb == "drag" && parts.size() >= 4) {
        // drag <from container>|<from text>|<to container>|<to text>[|<mods>[|<y fraction of the target>]] (container "#":
        // text is an element id): what the
        // original's MCP mouse_drag injects (move, press, 10 moves, release) between the two elements' points
        const auto find = [&](const std::string& _container, const std::string& _text) -> Rml::Element* {
          // "#" as the container: the element with that id (a part button)
          if (_container == "#") return root_->GetOwnerDocument()->GetElementById(_text);
          auto* c = root_->GetOwnerDocument()->GetElementById(_container);
          const auto tag = c && c->GetTagName() == "list" ? "listentry" : "treenode";
          for (auto* n : entries(c, tag))
            if (text_of(n) == _text) return n;
          return nullptr;
        };
        auto* from = find(parts[0], parts[1]);
        auto* to = find(parts[2], parts[3]);
        const int dmods = parts.size() > 4 ? std::atoi(parts[4].c_str()) : 0;
        const float fy = parts.size() > 5 ? static_cast<float>(std::atof(parts[5].c_str())) : 0.5f;
        last_target_ = from && to ? from->GetAddress() + " -> " + to->GetAddress() : "none: " + line;
        if (!from || !to) continue;
        float fit = 1.0f;
        if (auto* ctx = root_->GetContext()) {
          const auto dims = ctx->GetDimensions();
          const auto body = root_->GetOwnerDocument()->GetBox().GetSize(Rml::BoxArea::Border);
          if (body.x > 0 && body.y > 0 && (body.x > dims.x || body.y > dims.y)) fit = std::min(dims.x / body.x, dims.y / body.y);
        }
        const auto point = [&](Rml::Element* _e, const float _fy) {
          const auto off = _e->GetAbsoluteOffset(Rml::BoxArea::Border);
          const auto size = _e->GetBox().GetSize(Rml::BoxArea::Border);
          return Rml::Vector2i{static_cast<int>((off.x + size.x * 0.5f) * fit), static_cast<int>((off.y + size.y * _fy) * fit)};
        };
        const auto a = point(from, 0.5f);
        const auto b = point(to, fy);
        context->ProcessMouseMove(a.x, a.y, dmods);
        context->ProcessMouseButtonDown(0, dmods);
        constexpr int steps = 10;
        for (int i = 1; i <= steps; ++i) {
          const float t = static_cast<float>(i) / steps;
          context->ProcessMouseMove(a.x + static_cast<int>((b.x - a.x) * t), a.y + static_cast<int>((b.y - a.y) * t), dmods);
        }
        context->ProcessMouseButtonUp(0, dmods);
      } else if (verb == "computed" && !parts.empty()) {
        // computed <selector>|<property>...: the element's computed values, reported as "computed"
        computed_ = "{";
        if (auto* e = root_->GetOwnerDocument()->QuerySelector(parts[0])) {
          bool first = true;
          for (size_t i = 1; i < parts.size(); ++i) {
            const auto* prop = e->GetProperty(parts[i]);
            computed_ += std::string(first ? "" : ",") + json(parts[i]) + ":" + json(prop ? prop->ToString() : "");
            first = false;
          }
        }
        computed_ += "}";
      } else if (verb == "boxes" && !parts.empty()) {
        // boxes <selector>: border boxes of every match in context px, the context's dp ratio and size, reported
        // as "boxes" (the same box the original's MCP find_elements reports)
        auto* doc = root_->GetOwnerDocument();
        Rml::ElementList found;
        doc->QuerySelectorAll(found, parts[0]);
        auto* ctx = doc->GetContext();
        boxes_ = "{\"dp_ratio\":" + std::to_string(ctx->GetDensityIndependentPixelRatio()) +
                 ",\"context\":[" + std::to_string(ctx->GetDimensions().x) + "," + std::to_string(ctx->GetDimensions().y) +
                 "],\"boxes\":[";
        bool first = true;
        for (auto* e : found) {
          const auto o = e->GetAbsoluteOffset(Rml::BoxArea::Border);
          const auto z = e->GetBox().GetSize(Rml::BoxArea::Border);
          boxes_ += std::string(first ? "" : ",") + "[" + std::to_string(o.x) + "," + std::to_string(o.y) + "," +
                    std::to_string(z.x) + "," + std::to_string(z.y) + "," + (e->IsVisible() ? "1" : "0") + "]";
          first = false;
        }
        boxes_ += "]}";
      } else if (verb == "answer" && parts.size() > 1) {
        // answer <id>|yes|no|ok|cancel
        (void)dialogs::answer(static_cast<uint32_t>(std::atoi(parts[0].c_str())), parts[1] == "yes" || parts[1] == "ok");
      } else if (verb == "answerfiles" && !parts.empty()) {
        // answerfiles <id>[|<path>...]: no path cancels
        (void)dialogs::answer_files(static_cast<uint32_t>(std::atoi(parts[0].c_str())), {parts.begin() + 1, parts.end()});
      } else if (verb == "text") {
        context->ProcessTextInput(arg);
      } else if (verb == "key") {
        const auto key = static_cast<Rml::Input::KeyIdentifier>(std::atoi(parts[0].c_str()));
        context->ProcessKeyDown(key, parts.size() > 1 ? std::atoi(parts[1].c_str()) : 0);
        context->ProcessKeyUp(key, parts.size() > 1 ? std::atoi(parts[1].c_str()) : 0);
      }
    }
  }

  Rml::Element* root_;
  std::string dir_;
  double next_ = 0.0;
  std::string last_;
  std::vector<NodalRmlPatchManagerPage::ProbeClick> clicks_;
  NodalRmlPatchManagerPage::ProbeClick last_click_;
  std::string last_target_;
  std::string computed_;
  std::string boxes_;
  // commands run so far, kept across pages: a page switch can reload the document and recreate the page
  static inline size_t done_ = 0;
};

// jucePluginEditorLib::Editor::createValidFilename
std::string valid_export_filename(pluginLib::FileType& type, const std::string& file) {
  const auto ext = std::filesystem::path(file).extension().string();
  const auto lower = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
  const auto e = lower(ext);
  if (e.size() > 1 && e.substr(1) == lower(type.type())) return file;
  if (e == ".mid") { type = pluginLib::FileType::Mid; return file; }
  if (e == ".syx") { type = pluginLib::FileType::Syx; return file; }
  return file + "." + type.type();
}

// jucePluginEditorLib::Editor::savePresets
bool save_presets(const pluginLib::FileType& type, const std::string& path, const synthLib::SysexBufferList& presets) {
  if (presets.empty()) return false;
  if (type == pluginLib::FileType::Mid) return synthLib::SysexToMidi::write(path.c_str(), presets);
  std::vector<uint8_t> bytes;
  for (const auto& p : presets) bytes.insert(bytes.end(), p.begin(), p.end());
  return baseLib::filesystem::atomicReplace(path, bytes.data(), bytes.size());
}

// The framework's File type's currentApplicationFile's parent: in a plug-in that is the folder holding the
// plug-in bundle (where the original's first save dialog opens)
std::string plugin_bundle_folder() {
  Dl_info info{};
  if (!dladdr(reinterpret_cast<const void*>(&plugin_bundle_folder), &info) || !info.dli_fname) return {};
  std::string path = info.dli_fname;
  for (const auto* ext : {".component/", ".clap/", ".vst3/", ".app/"})
    if (const auto at = path.find(ext); at != std::string::npos) {
      path = path.substr(0, at + std::string(ext).size() - 1);
      break;
    }
  return std::filesystem::path(path).parent_path().string();
}

// jucePluginEditorLib::patchManager::PatchManager::exportPresets and Editor::savePreset
void export_presets(NodalPatchManager& pm, std::vector<pluginLib::patchDB::PatchPtr> patches, const pluginLib::FileType& fileType) {
  auto run = [&pm, patches, fileType] {
    auto sorted = patches;
    pluginLib::patchManager::sortPatches(sorted, pluginLib::patchDB::SourceType::LocalStorage);
    const auto savePath = nodal_patch_manager_config_get_string("save_path", "");
    dialogs::FileDesc desc;
    desc.title = "Save preset(s) as " + fileType.type();
    desc.initialPath = savePath.empty() ? plugin_bundle_folder() : savePath;
    desc.patterns = "*." + fileType.type();
    desc.save = true;
    dialogs::show_file(desc, [&pm, sorted, fileType](const std::vector<std::string>& files) {
      if (files.empty()) return;
      const auto file = files.front();
      nodal_patch_manager_config_set_string("save_path", std::filesystem::path(file).parent_path().string());
      const auto write = [&pm, sorted, fileType, file] {
        auto type = fileType;
        const auto name = valid_export_filename(type, file);
        synthLib::SysexBufferList data;
        uint32_t index = 0;
        for (const auto& patch : sorted) {
          // consecutive program numbers for the exported patches
          auto p = std::make_shared<pluginLib::patchDB::Patch>();
          p->replaceData(*patch);
          p->modifications = patch->modifications;
          p->bank = index >> 7;
          p->program = index & 0x7ff;
          ++index;
          const auto sysex = pm.applyModifications(p, type, pluginLib::ExportType::File);
          if (!sysex.empty()) data.push_back(sysex);
        }
        if (!save_presets(type, name, data))
          dialogs::show_message(dialogs::Type::Ok, "Save failed", "Failed to write data to " + file, {});
      };
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec)) {
        write();
        return;
      }
      dialogs::show_message(dialogs::Type::YesNo, "File exists", "Do you want to overwrite the existing file?",
                            [write](const bool yes) { if (yes) write(); });
    });
  };
  if (patches.size() > 128) {
    dialogs::show_message(dialogs::Type::OkCancel, "Patch Manager",
                          "You are trying to export more than 128 presets into a single file. Note that this dump exceeds the size of one bank and may not be compatible with your hardware",
                          [run](const bool ok) { if (ok) run(); });
  } else {
    run();
  }
}

class NodalPatchManagerPage final : public NodalRmlPatchManagerPage,
                                    public pulpPatchManagerUi::PatchManagerUiRml::Host {
 public:
  NodalPatchManagerPage(NodalPatchManager& pm, Rml::Element* root)
      : pm_(pm), root_(root->GetObserverPtr()), probe_(root) {
    probe_.current_part = [this] { return pm_.getCurrentPart(); };
    probe_.device_hashes = [this] {
      const auto part = pm_.getCurrentPart();
      std::string device, selected;
      // the part's single and the multi: a performance loads into the multi
      for (const uint64_t multi : {uint64_t{0}, uint64_t{1}}) {
        pluginLib::patchDB::Data dump;
        if (pm_.requestPatchForPart(dump, part, multi))
          if (const auto p = pm_.initializePatch(std::move(dump), {})) {
            // the patch has no source: PatchKey(*p) would throw on its expired weak source
            static constexpr char digits[] = "0123456789abcdef";
            std::string h;
            for (const auto b : p->hash) { h += digits[b >> 4]; h += digits[b & 15]; }
            device += (device.empty() ? "" : " ") + h;
          }
      }
      const auto key = pm_.getState().getPatch(part);
      if (key.isValid()) selected = key.toString(false);
      // keys are "prog|N|hash|H"; only the hash identifies the sound
      const auto hash = [](const std::string& k) { const auto i = k.find("hash|"); return i == std::string::npos ? k : k.substr(i + 5); };
      return std::make_pair(device, hash(selected));
    };
    ui_ = std::make_unique<pulpPatchManagerUi::PatchManagerUiRml>(pm_, *this, root, model_, nodal_ui_config());
    ui_->attach();
    shown_part_ = pm_.getCurrentPart();
    // the performance slots A-D are the part buttons (n2xJucePlugin::Parts): drag a part, drop on a part
    if (auto* doc = root->GetOwnerDocument()) {
      uint8_t part = 0;
      for (const char* id : {"PerfSlotActiveA", "PerfSlotActiveB", "PerfSlotActiveC", "PerfSlotActiveD"}) {
        if (auto* button = doc->GetElementById(id))
          part_buttons_.push_back(std::make_unique<pulpPatchManagerUi::PartButton>(button, *ui_, part));
        ++part;
      }
    }
  }

  ~NodalPatchManagerPage() override {
    file_drag_.exit();
    part_buttons_.clear();
    ui_.reset();
    // files written for drags out of the editor, as the original's editor removes them when it closes
    std::error_code ec;
    for (const auto& f : drag_files_) std::filesystem::remove(f, ec);
  }

  bool drag_out(int x, int y, std::vector<std::string>& files, std::string& name) override {
    auto* source = pulpPatchManagerUi::rml::DragSource::current();
    if (!source || source == drag_out_source_) return false;
    auto* context = root_ ? root_->GetContext() : nullptr;
    if (!context) return false;
    const auto dims = context->GetDimensions();
    if (x >= 0 && y >= 0 && x < dims.x && y < dims.y) return false;
    auto* data = source->getDragData();
    if (!data || !data->canExportAsFiles()) return false;
    bool temporary = false;
    if (!data->getFilesForExport(files, temporary) || files.empty()) return false;
    drag_out_source_ = source;
    name = std::filesystem::path(files.front()).filename().string();
    return true;
  }

  // n2x Editor::onBtSave: the Store button's menu, Program then Performance, at the click
  bool open_store_menu(float x, float y) override {
    if (!root_) return false;
    pulpPatchManagerUi::PatchManagerUiRml::Menu menu;
    const auto add = [&](const std::string& name, uint64_t user_data) {
      std::vector<NodalPatchManager::SaveMenuEntry> entries;
      const auto count = pm_.createSaveMenuEntries(entries, pm_.getCurrentPart(), name, user_data);
      for (auto& e : entries) menu.push_back({e.label, std::move(e.action)});
      return count;
    };
    if (add("Program", 0)) menu.push_back({});
    add("Performance", 1);
    pulpPatchManagerUi::PatchManagerUiRml::openMenuAt(std::move(menu), root_.get(), x, y);
    return true;
  }

  std::string productName() const override { return "NodalRed2x"; }

  std::string clipboardText() const override { return pulp::platform::Clipboard::get_text().value_or(std::string()); }
  void setClipboardText(const std::string& text) override { (void)pulp::platform::Clipboard::set_text(text); }
  std::string productVersion() const override { return NODAL_GEARMULATOR_VERSION; }
  uint32_t productVersionNumber() const override { return NODAL_GEARMULATOR_VERSION_NUMBER; }
  void showMessage(const std::string& title, const std::string& message) override {
    dialogs::show_message(dialogs::Type::Ok, title, message, [](bool) {});
  }

  bool writeDragFile(const std::string& file_name, const std::vector<pluginLib::patchDB::PatchPtr>& patches, std::string& path) override {
    synthLib::SysexBufferList data;
    for (const auto& patch : patches) {
      auto sysex = pm_.applyModifications(patch, pluginLib::FileType::Mid, pluginLib::ExportType::DragAndDrop);
      if (sysex.empty()) return false;
      data.emplace_back(std::move(sysex));
    }
    std::error_code ec;
    const auto target = (std::filesystem::temp_directory_path(ec) / file_name).string();
    if (ec || !synthLib::SysexToMidi::write(target.c_str(), data)) return false;
    drag_files_.push_back(target);
    path = target;
    return true;
  }

  bool file_drag(FileDrag phase, const std::vector<std::string>& files, int x, int y) override {
    // the host's drop target reports a leave before a drop too (pulp::view::dispatch_drop clears the
    // hover first): a leave only ends the drag if no drop follows before the next frame
    switch (phase) {
      case FileDrag::over:
        file_drag_leaving_ = false;
        if (file_drag_.active()) {
          file_drag_.move(x, y);
          return true;
        }
        return root_ && root_->GetOwnerDocument() && file_drag_.enter(*root_->GetOwnerDocument(), files, x, y);
      case FileDrag::exit:
        file_drag_leaving_ = file_drag_.active();
        return true;
      case FileDrag::drop:
        file_drag_leaving_ = false;
        if (!file_drag_.active()) return false;
        file_drag_.drop(x, y);
        return true;
    }
    return false;
  }

  bool tick(double now) override {
    if (drag_out_source_ && pulpPatchManagerUi::rml::DragSource::current() != drag_out_source_) drag_out_source_ = nullptr;
    if (file_drag_leaving_) {
      // left without a drop following
      file_drag_leaving_ = false;
      file_drag_.exit();
    }
    const auto before = pulpPatchManagerUi::rml::domChanges();
    // what jucePluginLib's PatchManager timer does every 200 ms on the message thread
    pm_.processPending();
    // jucePluginEditorLib's Editor::onCurrentPartChanged: another part selected in the editor shows that
    // part's patch, its source selected in the tree and its list
    if (const auto part = pm_.getCurrentPart(); part != shown_part_) {
      shown_part_ = part;
      pm_.setCurrentPart(part);
    }
    ui_->tick(now);
    probe_.tick(now, model_);
    return pulpPatchManagerUi::rml::domChanges() != before;
  }

  uint64_t model_generation() const override { return model_.getGeneration(); }

  bool take_probe_click(ProbeClick& click) override { return probe_.take_click(click); }

  bool overlay_active() const override { return pulpPatchManagerUi::PatchManagerUiRml::overlayActive(); }

  // A menu of the editor in the document: the page's own menu element, so it
  // takes the skin's menu styling and cascades its submenus on hover.
  bool open_menu(const NodalMenuModel& model, float x, float y,
                 std::function<void(const NodalMenuAction&)> run) override {
    if (model.empty() || !root_ || !run) return false;
    auto menu = build_menu(model, run);
    menu.runModal(root_.get(), Rml::Vector2f(x, y));
    return true;
  }

  const std::string* model_field(std::string_view name) const override {
    return model_.get(std::string(name));
  }

  int getConfigInt(const std::string& key, int fallback) const override {
    return pm_.hooks().get_config ? pm_.hooks().get_config(key, fallback) : fallback;
  }
  void setConfigInt(const std::string& key, int value) override {
    if (pm_.hooks().set_config) pm_.hooks().set_config(key, value);
  }

  // genericUI::MessageBox::FileDialogDesc as patchmanagerUiRml's group menus fill it
  void chooseFiles(const std::string& title, const bool folders, std::function<void(const std::vector<std::string>&)> done) override {
    dialogs::FileDesc desc;
    desc.title = title;
    desc.folders = folders;
    desc.multiple = true;
    dialogs::show_file(desc, std::move(done));
  }

  void confirm(const std::string& title, const std::string& message, std::function<void()> yes) override {
    dialogs::show_message(dialogs::Type::YesNo, title, message, [yes = std::move(yes)](const bool ok) { if (ok && yes) yes(); });
  }

  void revealFile(const std::string& path) override {
    // The framework's File type's revealToUser on a user bank that has no file yet shows its folder
    std::error_code ec;
    dialogs::reveal(std::filesystem::exists(path, ec) ? path : std::filesystem::path(path).parent_path().string());
  }

  // n2xEditor::createExportFileTypeMenu: .nl2, then jucePluginEditorLib's .syx and .mid
  using MenuEntry = pulpPatchManagerUi::PatchManagerUiRml::MenuEntry;
  MenuEntry exportMenu(const std::string& label, std::vector<pluginLib::patchDB::PatchPtr> patches) override {
    MenuEntry entry{label, {}, {}, false, true};
    auto* pm = &pm_;
    for (const auto* ext : {"nl2", "syx", "mid"}) {
      const pluginLib::FileType type = std::string(ext) == "nl2" ? n2xJucePlugin::fileType::g_nl2
                                       : std::string(ext) == "syx" ? pluginLib::FileType::Syx : pluginLib::FileType::Mid;
      entry.children.push_back({std::string(".") + ext, [pm, patches, type] { export_presets(*pm, patches, type); }});
    }
    return entry;
  }

 private:
  static pulpPatchManagerUi::rml::Menu build_menu(const NodalMenuModel& model,
                                                  const std::function<void(const NodalMenuAction&)>& run) {
    pulpPatchManagerUi::rml::Menu menu;
    for (const auto& item : model) {
      if (item.separator) {
        menu.addSeparator();
      } else if (item.is_submenu()) {
        menu.addSubMenu(item.label, std::make_shared<pulpPatchManagerUi::rml::Menu>(
                                        build_menu(item.children, run)));
      } else {
        menu.addEntry(item.label, item.enabled, item.checked,
                      [run, action = item.action] { run(action); });
      }
    }
    return menu;
  }

  NodalPatchManager& pm_;
  Rml::ObserverPtr<Rml::Element> root_;
  pulpPatchManagerUi::DataModel model_;
  pulpPatchManagerUi::rml::ExternalFileDrag file_drag_;
  bool file_drag_leaving_ = false;
  uint32_t shown_part_ = 0;  // the part whose patch the browser shows (attach shows the current one)
  const pulpPatchManagerUi::rml::DragSource* drag_out_source_ = nullptr;
  std::vector<std::string> drag_files_;
  std::unique_ptr<pulpPatchManagerUi::PatchManagerUiRml> ui_;
  std::vector<std::unique_ptr<pulpPatchManagerUi::PartButton>> part_buttons_;
  NodalPatchManagerProbe probe_;
};

std::filesystem::path config_path() {
  if (const auto* p = std::getenv("PULP_NODAL_PM_CONFIG_PATH"); p && *p) return p;
  if (const auto* home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) / "Library/Application Support/Pulp/Native Nodal Proof/patchmanager-ui.v1";
  return {};
}

std::mutex g_config_mutex;

std::map<std::string, std::string> read_config(const std::filesystem::path& path) {
  std::map<std::string, std::string> values;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    values[line.substr(0, eq)] = line.substr(eq + 1);
  }
  return values;
}

void write_config_value(const std::string& key, const std::string& value) {
  std::scoped_lock lock(g_config_mutex);
  const auto path = config_path();
  if (path.empty()) return;
  auto values = read_config(path);
  values[key] = value;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::stringstream out;
  for (const auto& [k, v] : values) out << k << '=' << v << '\n';
  const auto text = out.str();
  (void)baseLib::filesystem::atomicReplace(path.string(), reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

}  // namespace

int nodal_patch_manager_config_get(const std::string& key, const int fallback) {
  std::scoped_lock lock(g_config_mutex);
  const auto path = config_path();
  if (path.empty()) return fallback;
  const auto values = read_config(path);
  const auto it = values.find(key);
  if (it == values.end()) return fallback;
  try { return std::stoi(it->second); } catch (...) { return fallback; }
}

void nodal_patch_manager_config_set(const std::string& key, const int value) {
  write_config_value(key, std::to_string(value));
}

std::string nodal_patch_manager_config_get_string(const std::string& key, const std::string& fallback) {
  std::scoped_lock lock(g_config_mutex);
  const auto path = config_path();
  if (path.empty()) return fallback;
  const auto values = read_config(path);
  const auto it = values.find(key);
  return it == values.end() ? fallback : it->second;
}

void nodal_patch_manager_config_set_string(const std::string& key, const std::string& value) {
  write_config_value(key, value);
}

std::string NodalPatchManager::data_folder() { return nodal_pm_data_folder(); }

void NodalProgramChangeRouting::send_to_device(const synthLib::SMidiEvent& event) {
  std::scoped_lock lock(released_mutex_);
  released_.push_back(event);
}

uint8_t NodalProgramChangeRouting::route_events(std::vector<synthLib::SMidiEvent>& events,
                                                const std::vector<uint8_t>& routed) {
  // what the main thread released since the last block, then what a hold that
  // waited too long gives up now (jucePluginLib::Processor::processBlock)
  front_.clear();
  {
    std::scoped_lock lock(released_mutex_);
    front_.swap(released_);
  }
  router_.releaseStaleHold([this](const synthLib::SMidiEvent& event) { front_.push_back(event); });
  for (auto& event : front_) event.offset = 0;

  uint8_t loaded = 0;
  out_.clear();
  out_.insert(out_.end(), front_.begin(), front_.end());
  for (std::size_t i = 0; i < events.size(); ++i) {
    auto& event = events[i];
    if (!routed[i]) {
      out_.push_back(std::move(event));
      continue;
    }
    replacement_.clear();
    switch (router_.processMidiEvent(event, replacement_)) {
      case pluginLib::ProgramChangeRouter::Result::Forward:
        out_.push_back(std::move(event));
        break;
      case pluginLib::ProgramChangeRouter::Result::Held:
        break;
      case pluginLib::ProgramChangeRouter::Result::Consumed:
        // a program change that loads a patch from the patch manager
        for (auto& r : replacement_) {
          r.offset = event.offset;
          out_.push_back(std::move(r));
        }
        if (!replacement_.empty() && (event.a & 0x0f) < 4) loaded |= static_cast<uint8_t>(1u << (event.a & 0x0f));
        break;
    }
  }
  events.swap(out_);
  return loaded;
}

NodalPatchManager::NodalPatchManager(const std::string& folder, Hooks hooks, NodalProgramChangeRouting* routing)
    : PatchManager(folder), hooks_(std::move(hooks)) {
  // jucePluginEditorLib's PatchManager names, then n2x's "Patch Type"
  setTagTypeName(TagType::Category, "Category");
  setTagTypeName(TagType::Tag, "Tag");
  setTagTypeName(TagType::Favourites, "Favourite");
  setTagTypeName(TagType::CustomA, "Patch Type");
  // jucePluginLib's PatchManager timer and async updater: processPending() on the
  // main thread, with or without an editor
  driver_ = nodal_make_main_thread_driver([this] { processPending(); }, 200);
  setPendingNotifier([driver = driver_.get()] { driver->notify(); });
  if (routing)
    connectProgramChangeRouter(routing->router(),
                               [routing](const synthLib::SMidiEvent& event) { routing->send_to_device(event); });
  startLoaderThread();
}

NodalPatchManager::~NodalPatchManager() {
  driver_.reset();  // no processPending() after this
  shutdown();
  stopLoaderThread();
}

pluginLib::patchDB::Data NodalPatchManager::prepareProgramChangeData(const pluginLib::patchDB::PatchPtr& patch) const {
  // n2xPatchManager: activatePatch() sends a patch as it is
  return patch->sysex;
}

bool NodalPatchManager::createProgramChangeEvents(std::vector<synthLib::SMidiEvent>& events,
                                                  const pluginLib::patchDB::PatchPtr&,
                                                  const pluginLib::patchDB::Data& data, const uint32_t part) const {
  // n2xPatchManager: a single goes into the part's edit buffer right away
  // (Controller::createSingleEditBufferDump); a performance loads on the main thread
  if (part >= 4 || !n2x::State::isSingleDump(data)) return false;
  auto dump = data;
  dump[n2x::SysexIndex::IdxMsgType] = n2x::SysexByte::SingleDumpBankEditBuffer;
  dump[n2x::SysexIndex::IdxMsgSpec] = static_cast<uint8_t>(part);
  dump[n2x::SysexIndex::IdxDevice] = n2x::DefaultDeviceId;
  synthLib::SMidiEvent event(synthLib::MidiEventSource::Editor);
  event.sysex = n2x::State::validateDump(dump);
  events.push_back(std::move(event));
  return true;
}

void NodalPatchManager::onProgramChangeLoaded(const pluginLib::patchDB::PatchPtr& patch, const uint32_t part) {
  if (hooks_.program_change_loaded) hooks_.program_change_loaded(patch, part);
  onPatchActivated(patch, part);
}

uint32_t NodalPatchManager::getCurrentPart() const {
  return hooks_.current_part ? hooks_.current_part() : 0;
}

bool NodalPatchManager::activatePatch(const pluginLib::patchDB::PatchPtr& patch, const uint32_t part) {
  // n2x's Controller::activatePatch(_patch->sysex, part): a single into the part's edit
  // buffer, a multi into the multi edit buffer
  if (!patch || !hooks_.activate || !hooks_.activate(patch->sysex, part, patch)) return false;
  onPatchActivated(patch, part);
  return true;
}

uint32_t NodalPatchManager::createSaveMenuEntries(std::vector<SaveMenuEntry>& menu, const uint32_t part,
                                                 const std::string& name, const uint64_t userData) {
  using pluginLib::patchDB::SourceType;
  uint32_t added = 0;

  // the part's patch, when it comes from a user bank: overwrite it there
  const auto key = getState().getPatch(part);
  if (key.isValid() && key.source && key.source->type == SourceType::LocalStorage) {
    // the key a state holds may carry a copy of its source: the real one is the database's
    if (const auto ds = getDataSource(*key.source)) {
      if (const auto p = ds->getPatch(key); p && *p == key) {
        ++added;
        menu.push_back({"Overwrite '" + p->getName() + "' in user bank '" + ds->name + "' with " + name,
                        [this, p, part, userData] {
                          if (const auto patch = pluginLib::patchDB::DB::requestPatchForPart(part, userData)) {
                            replacePatch(p, patch);
                            getMutableState().setSelectedPatch(part, pluginLib::patchDB::PatchKey(*p),
                                                               getState().getSearchHandle(part));
                          }
                        }});
      }
    }
  }

  const auto banks = getDataSourcesOfSourceType(SourceType::LocalStorage);
  if (!banks.empty()) {
    if (added) menu.push_back({});
    for (const auto& ds : banks) {
      ++added;
      menu.push_back({"Add " + name + " to user bank '" + ds->name + "'", [this, ds, part, userData] {
                        if (const auto patch = pluginLib::patchDB::DB::requestPatchForPart(part, userData))
                          copyPatchesToLocalStorage(ds, {patch}, static_cast<int>(part));
                      }});
    }
  } else {
    ++added;
    menu.push_back({"Create new user bank and add " + name, [this, part, userData] {
                      const auto patch = pluginLib::patchDB::DB::requestPatchForPart(part, userData);
                      if (!patch) return;
                      pluginLib::patchDB::DataSource ds;
                      ds.name = "User Bank";
                      ds.type = SourceType::LocalStorage;
                      ds.origin = pluginLib::patchDB::DataSourceOrigin::Manual;
                      ds.timestamp = std::chrono::system_clock::now();
                      addDataSource(ds, false, [this, patch, part](const bool success, const std::shared_ptr<pluginLib::patchDB::DataSourceNode>& node) {
                        if (success) copyPatchesToLocalStorage(node, {patch}, static_cast<int>(part));
                      });
                    }});
  }
  return added;
}

void NodalPatchManager::onPatchActivated(const pluginLib::patchDB::PatchPtr& patch, const uint32_t part) {
  // n2x's Editor::onPatchActivated: a performance (a multi) is the patch of every part, so each part's
  // selection follows it; a single concerns its part only
  if (!patch || patch->sysex.size() != n2x::g_multiDumpSize) return;
  for (uint32_t p = 0; p < 4; ++p)
    if (p != part) setSelectedPatch(p, patch);
}

bool NodalPatchManager::requestPatchForPart(pluginLib::patchDB::Data& data, const uint32_t part, const uint64_t userData) {
  // n2xPatchManager::requestPatchForPart: a multi dump (bank A, program 0) when userData is set,
  // otherwise the part's single as a bank A program 0 dump
  if (!hooks_.current_dump || !hooks_.current_dump(data, part, userData != 0) || data.size() <= n2x::IdxMsgSpec)
    return false;
  data[n2x::IdxMsgType] = userData ? static_cast<uint8_t>(n2x::SysexByte::MultiDumpBankA)
                                   : static_cast<uint8_t>(n2x::SysexByte::SingleDumpBankA);
  data[n2x::IdxMsgSpec] = 0;
  return true;
}

pluginLib::patchDB::PatchPtr NodalPatchManager::initializePatch(pluginLib::patchDB::Data&& sysex, const std::string& defaultName) {
  return n2xJucePlugin::patchDbLogic::initializePatch(std::move(sysex), defaultName);
}

pluginLib::patchDB::Data NodalPatchManager::applyModifications(const pluginLib::patchDB::PatchPtr& patch,
                                                               const pluginLib::FileType& fileType,
                                                               const pluginLib::ExportType exportType) const {
  return n2xJucePlugin::patchDbLogic::applyModifications(patch, fileType, exportType);
}

std::string NodalPatchManager::current_patch_clipboard_text() {
  pluginLib::patchDB::Data dump;
  if (!requestPatchForPart(dump, getCurrentPart(), 0) || dump.size() != n2x::g_singleDumpSize) return {};
  // The part's data sits in a dump without its header and trailer. The source's
  // createSingleDump writes a complete one, so a clipboard payload gets the
  // same: the header and trailer of a default single, this part's data.
  n2x::State::SingleDump complete{};
  n2x::State::createDefaultSingle(complete, 0, n2x::SingleDumpBankA);
  std::copy_n(dump.begin() + n2x::g_sysexHeaderSize, n2x::g_singleDataSize,
              complete.begin() + n2x::g_sysexHeaderSize);
  dump.assign(complete.begin(), complete.end());
  const auto patch = createPatch(std::move(dump), {});
  if (!patch) return {};
  const auto data = applyModifications(patch, pluginLib::FileType::Empty, pluginLib::ExportType::Clipboard);
  return nodal_patch_clipboard_text(std::vector<uint8_t>(data.begin(), data.end()));
}

bool NodalPatchManager::find_similar(const std::string& name, int value, int offset_min, int offset_max) {
  pluginLib::patchDB::SearchRequest request;
  request.customCompareFunc = [name, value, offset_min, offset_max](const pluginLib::patchDB::Patch& patch) {
    // Only singles carry the parameter; a performance never matches.
    if (patch.sysex.size() != n2x::g_singleDumpSize || !n2x::State::isSingleDump(patch.sysex)) return false;
    n2x::State::SingleDump single{};
    std::copy_n(patch.sysex.begin(), single.size(), single.begin());
    const auto found = nodal_read_param(single, name);
    return found && *found >= value + offset_min && *found <= value + offset_max;
  };
  const auto handle = search(std::move(request));
  if (handle == pluginLib::patchDB::g_invalidSearchHandle) return false;
  if (auto* ui = getUi()) ui->setCustomSearch(handle);
  return true;
}

std::vector<pluginLib::patchDB::PatchPtr> NodalPatchManager::patches_from_text(const std::string& text) {
  const auto clipboard = nodal_clipboard_parse(text);
  if (clipboard.sysex.empty()) return {};
  pluginLib::patchDB::DataList results;
  const pluginLib::patchDB::Data sysex(clipboard.sysex.begin(), clipboard.sysex.end());
  if (!parseFileData(results, sysex, {})) return {};
  std::vector<pluginLib::patchDB::PatchPtr> patches;
  for (auto& result : results)
    if (const auto patch = createPatch(std::move(result), {})) patches.push_back(patch);
  return patches;
}

bool NodalPatchManager::activate_patch_from_text(const std::string& text) {
  const auto patches = patches_from_text(text);
  return patches.size() == 1 && activatePatch(patches.front(), getCurrentPart());
}

std::unique_ptr<NodalRmlPatchManagerPage> NodalPatchManager::create_page(Rml::Element* root) {
  if (!root) return nullptr;
  return std::make_unique<NodalPatchManagerPage>(*this, root);
}

}  // namespace pulp_importer_native_nodal
