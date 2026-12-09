// Nodal's processor and editor, unchanged, in the Pulp build's editor window, headless (no host view):
// - the window opens the skin at the size the shared layout gives for the stored scale, and a new scale
//   resizes it and is stored in the test product's settings file;
// - a host resize to the minimum keeps the stored scale;
// - exporting the skin as the skins page does (exportSkinToFolder into getUserSkinFolder) writes into the
//   test product's own folder, and nothing is written under the original's data folder.
// The data folders live under a temporary TUS_DATA_FOLDER. The ROM search also covers the module's own
// folders, so on a machine with a ROM there the device boots; without one the processor runs its dummy
// device. No audio device is opened. Exit 0 on success; every failure is printed.

#include "editorWindowPulp.h"
#include "configPulp.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#if GM_TEST_ROMSELECTOR
#include "juceRmlUi/rmlElemComboBox.h"
#include "jeLib/romloader.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/Property.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include <unistd.h>

#ifndef GM_PULP_HAS_XML_PROPERTIES
#define GM_PULP_HAS_XML_PROPERTIES 0
#endif

// the product under test (its processor's name): Nodal unless the build names another
#ifndef GM_TEST_PRODUCT
#define GM_TEST_PRODUCT "NodalRed2x"
#endif

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	int countFiles(const std::filesystem::path& _dir, bool _print)
	{
		int n = 0;
		std::error_code ec;
		for (auto it = std::filesystem::recursive_directory_iterator(_dir, ec); it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
		{
			if (it->is_regular_file())
			{
				++n;
				if (_print)
					std::printf("     file: %s\n", it->path().string().c_str());
			}
		}
		return n;
	}
}

int main()
{
	bool skipped = false;
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpEditorWindowTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	// the skin at its default size, whatever this machine's screen: a skin larger than the screen is fitted down
	jucePluginEditorLib::EditorWindowPulp::setVisibleScreenSizeForTest({1000000, 1000000});

	// no dialog in a headless run: the disclaimer counts as seen, as on a machine that ran the product before. The
	// settings file is the test product's own (<product>.pulp) or, in a build that shares the original's settings,
	// the original's folder, so both are seeded
	for (const char* suffix : {".pulp", ""})
	{
		auto seed = jucePluginEditorLib::createConfigPulp((root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + suffix) / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string());
		seed->setValue("disclaimerSeen", true);
		seed->saveIfNeeded();
	}
	// the seed in the original's folder is the test's own file; what the run adds to it is what is checked
	const auto seededInOriginal = countFiles(root / "The Usual Suspects" / GM_TEST_PRODUCT, false);

	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
		check(processor != nullptr, "gmCreateProcessor gives an editor processor");
		if (!processor)
			return 1;

		const auto original = fs::path(processor->getDataFolder());
		const auto own = fs::path(processor->getUserDataFolder());
		const bool shared = own == original;

		{
			jucePluginEditorLib::EditorWindowPulp window(*processor);
			auto& state = window.getState();

			check(state.hasSkin(), "a skin is loaded: " + state.getCurrentSkin().filename);
			check(state.getEditor() != nullptr && state.getWidth() > 0 && state.getHeight() > 0, "the editor has a size: " +
				std::to_string(state.getWidth()) + "x" + std::to_string(state.getHeight()));

			const auto expected100 = jucePluginEditorLib::WindowSize{static_cast<int>(static_cast<float>(state.getWidth()) * state.getRootScale()),
				static_cast<int>(static_cast<float>(state.getHeight()) * state.getRootScale())};
			const auto size = window.getSize();
			check(size.width == expected100.width && size.height == expected100.height, "the window opens at scale 100: " +
				std::to_string(size.width) + "x" + std::to_string(size.height));

#if GM_TEST_ROMSELECTOR
			// JE-8086's ROM selector: one entry per ROM found, "<No ROM found>" when there is none (as on this machine:
			// ROM-blind beyond that). Since 2.2.27 it is the firmware selector (jucePluginEditorLib::FirmwareSelector),
			// so clicks reach it: pointer events are not none
			{
				auto* combo = dynamic_cast<juceRmlUi::ElemComboBox*>(state.getEditor()->getDocument()->GetElementById("romselector"));
				check(combo != nullptr, "rom selector: found");
				if (combo)
				{
					size_t entries = 0;
					for (size_t i = 0; i < 64; ++i)
					{
						combo->setSelectedIndex(i, false);
						if (combo->getSelectedIndex() != static_cast<int>(i))
							break;
						++entries;
					}
					const auto expected = jeLib::RomLoader::findROMs().size();
					const auto* pe = combo->GetProperty(Rml::PropertyId::PointerEvents);
					check(entries == (expected ? expected : 1), "rom selector: " + std::to_string(entries) + " entries for " + std::to_string(expected) + " ROM(s) found");
					check(!pe || pe->Get<Rml::Style::PointerEvents>(combo->GetCoreInstance()) != Rml::Style::PointerEvents::None, "rom selector: clicks reach it (the firmware selector)");
					if (expected == 0)
						std::printf("     rom selector: ROM-blind (no ROM on this machine), only the <No ROM found> entry is checked\n");
				}
			}
#endif

			// the corner resizer's size for a drag depends on the drag alone: a steady drag, along the aspect's
			// diagonal or not, out, in, along one side or out on one side and in on the other, gives sizes that keep
			// one direction, each at the aspect within a pixel, each step no larger than the pointer's, and ends
			// elsewhere than it began
			{
				const auto& l = window.getLimits();
				const double a = l.aspectRatio > 0.0 ? l.aspectRatio : 1.0;
				const struct { double dx, dy; } drags[] = {{9, 1}, {1, 7}, {6, 6}, {a * 4, 4}, {9, 0}, {0, 7}, {-9, 0}, {0, -7}, {-9, -1}, {-6, -2}, {9, -3}, {-3, 7}};
				int bad = 0;
				std::string firstBad;
				for (const auto& d : drags)
				{
					const auto end = jucePluginEditorLib::EditorWindowPulp::cornerDragSize(size, d.dx * 30, d.dy * 30, l);
					const int dir = end.width > size.width ? 1 : -1;
					auto prev = size;
					bool ok = end.width != size.width;
					for (int i = 1; i <= 30; ++i)
					{
						const auto s = jucePluginEditorLib::EditorWindowPulp::cornerDragSize(size, d.dx * i, d.dy * i, l);
						const bool keeps = (s.width - prev.width) * dir >= 0 && (s.height - prev.height) * dir >= 0;
						const bool onAspect = l.aspectRatio <= 0.0 || std::abs(s.width - s.height * l.aspectRatio) <= 0.5 + 0.5 * l.aspectRatio;
						const bool small = std::abs(s.width - prev.width) <= std::max(std::abs(d.dx), std::abs(d.dy) * a) + 1 &&
							std::abs(s.height - prev.height) <= std::max(std::abs(d.dy), std::abs(d.dx) / a) + 1;
						if (!(keeps && onAspect && small))
							ok = false;
						if (!ok && bad == 0 && firstBad.empty())
							firstBad = " (first: drag " + std::to_string(d.dx) + "," + std::to_string(d.dy) + " step " + std::to_string(i) + ": " +
								std::to_string(prev.width) + "x" + std::to_string(prev.height) + " -> " + std::to_string(s.width) + "x" + std::to_string(s.height) + ")";
						prev = s;
					}
					bad += ok ? 0 : 1;
				}
				check(bad == 0, "corner drags out, in, along one side and across give sizes that keep one direction, at the aspect, in steps no larger than the pointer's" + firstBad);
			}

			// without an aspect (a skin in the free window mode: no shipped skin is one, so its limits are made up here)
			// a corner drag is the start plus the pointer's travel, within the limits
			{
				jucePluginEditorLib::EditorWindowLayout::Limits free;
				free.minWidth = 400; free.minHeight = 300; free.maxWidth = 3000; free.maxHeight = 2000;
				const jucePluginEditorLib::WindowSize start{1000, 700};
				const auto a = jucePluginEditorLib::EditorWindowPulp::cornerDragSize(start, 120.4, -35.6, free);
				const auto b = jucePluginEditorLib::EditorWindowPulp::cornerDragSize(start, -900, 5000, free);
				check(a.width == 1120 && a.height == 664 && b.width == 400 && b.height == 2000,
					"free window: a corner drag follows the pointer on each side, within the limits (" + std::to_string(a.width) + "x" + std::to_string(a.height) +
					", " + std::to_string(b.width) + "x" + std::to_string(b.height) + ")");
			}

			// a new scale, as the scale menu sets it
			jucePluginEditorLib::WindowSize requested;
			window.onRequestSize = [&](const jucePluginEditorLib::WindowSize& _s) { requested = _s; };
			state.evSetGuiScale(150);
			const auto expected150 = jucePluginEditorLib::WindowSize{static_cast<int>(static_cast<float>(state.getWidth()) * (1.5f * state.getRootScale())),
				static_cast<int>(static_cast<float>(state.getHeight()) * (1.5f * state.getRootScale()))};
			check(window.getSize().width == expected150.width && window.getSize().height == expected150.height, "scale 150 resizes the window");
			check(requested.width == expected150.width && requested.height == expected150.height, "and asks the host for that size");
			check(processor->getConfig().getValue("scale") == "150.0", "scale 150 is stored: " + processor->getConfig().getValue("scale"));

			// the host shrinks the view to the minimum: the stored scale stays
			const auto& limits = window.getLimits();
			window.hostResized({limits.minWidth, limits.minHeight});
			check(processor->getConfig().getValue("scale") == "150.0", "a resize to the minimum keeps the stored scale");

			// export the skin as the skins page does
			const auto& skin = state.getCurrentSkin();
			const auto before = countFiles(original, false);
			const auto res = state.exportSkinToFolder(skin, state.getUserSkinFolder());
			check(res.empty(), "skin exported" + (res.empty() ? std::string() : ": " + res));
			const auto exported = countFiles(own / "skins", false);
			check(exported > 0, "the export is in the test product's skins folder (" + std::to_string(exported) + " files)");
			// a build that shares the original's settings keeps its own files in the original's folder; otherwise the
			// original's folder is never written
			if (!shared)
				check(countFiles(original, true) == before, "nothing new under the original's data folder");
		}

		if (!shared)
			check(countFiles(original, true) == seededInOriginal, "the original's data folder holds no file but the test's seed at the end");
#if GM_PULP_HAS_XML_PROPERTIES
		check(fs::is_regular_file(own / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")), "the settings file is in the test product's folder");
#else
		std::printf("SKIP the settings file is in the test product's folder: no XmlPropertiesFile in this build, settings stay in memory\n");
		skipped = true;
#endif
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : skipped ? "ok, with a skipped check" : "all ok");
	// a skipped check is not a pass: ctest reports the test skipped (SKIP_RETURN_CODE 77)
	return g_failures ? 1 : skipped ? 77 : 0;
}
