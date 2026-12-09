// Offscreen PNGs of a product's Pulp-lane editor through the OpenGL 3 backend, without a window or a native surface: the
// portable counterpart of editorCapture.mm (same pages, scales and file names), for platforms whose SDK has no native
// surface yet (Linux: EGL, Mesa). Not a test.
//
// Where Pulp has no main-thread backend (Linux today), the component's frame timer never fires, so this tool drives the
// update itself: RmlComponent::resize at the current size runs one update, as the timer would. Data under a temporary
// TUS_DATA_FOLDER, dialogs headless. Usage: <exe> <output folder> [suffix] [scale]; files are
// <product>-<skin>-<scale>-<page>-<suffix>.png.

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"
#include "pulpGl3Backend.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"
#include "juceRmlUi/juceRmlComponent.h"

#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"

#include "lodepng.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	// an offscreen parent: the GL3 offscreen backend draws into its own framebuffer and never touches it
	int g_offscreenParent = 0;

	juceRmlUi::RmlComponent* g_rml = nullptr;

	// one update, as the frame timer would run it, then a little time for the render thread
	void pump(const double _seconds)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(_seconds);
		while (std::chrono::steady_clock::now() < end)
		{
			if (g_rml)
				g_rml->resize(g_rml->getWidth(), g_rml->getHeight());
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
	}

	bool pumpUntil(const std::function<bool()>& _done, const double _seconds)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(_seconds);
		while (!_done() && std::chrono::steady_clock::now() < end)
			pump(0.02);
		return _done();
	}

	bool writePng(const juceRmlUi::RmlImage& _image, const std::string& _path)
	{
		if (_image.width == 0 || _image.height == 0 || _image.pixels.size() < size_t(_image.width) * _image.height * 4)
			return false;
		// the renderer reads back BGRA, premultiplied; the frame is opaque (a black clear first), so straight RGBA is a swap
		std::vector<unsigned char> rgba(_image.pixels.begin(), _image.pixels.end());
		for (size_t i = 0; i + 3 < rgba.size(); i += 4)
			std::swap(rgba[i], rgba[i + 2]);
		return lodepng::encode(_path, rgba, _image.width, _image.height) == 0;
	}

	std::string clean(std::string _s)
	{
		for (auto& c : _s)
			if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-')
				c = '_';
		return _s;
	}

	// the buttons of the top-level tab groups, by group, in tab order (as editorCapture.mm)
	std::map<std::string, std::map<int, Rml::Element*>> tabButtons(Rml::Element* _root)
	{
		std::map<std::string, std::map<int, Rml::Element*>> out;
		std::function<void(Rml::Element*)> walk = [&](Rml::Element* _e)
		{
			const auto group = _e->GetAttribute<Rml::String>("tabgroup", "");
			const auto button = _e->GetAttribute<Rml::String>("tabbutton", "");
			if (!group.empty() && !button.empty() && (group == "pages" || group == "main" || group == "Root"))
				out[group].emplace(std::atoi(button.c_str()), _e);
			for (int i = 0; i < _e->GetNumChildren(); ++i)
				walk(_e->GetChild(i));
		};
		walk(_root);
		return out;
	}

	int g_written = 0, g_failed = 0;

	void capture(juceRmlUi::RmlComponent& _rml, const std::string& _path)
	{
		juceRmlUi::RmlImage shot;
		bool got = false;
		const bool asked = _rml.takeScreenshot([&](const juceRmlUi::RmlImage& _image) { shot = _image; got = true; });
		const bool ok = asked && pumpUntil([&] { return got; }, 10.0) && writePng(shot, _path);
		std::printf("%s %s %ux%u\n", ok ? "CAPTURE" : "CAPTURE_FAILED", _path.c_str(), shot.width, shot.height);
		(ok ? g_written : g_failed)++;
	}

	void captureAll(jucePluginEditorLib::Processor& _processor, const std::string& _dir, const std::string& _scaleName, const std::string& _suffix)
	{
		jucePluginEditorLib::EditorWindowPulp window(_processor);
		auto& state = window.getState();
		const auto size = window.getSize();
		if (!window.attach(&g_offscreenParent))
		{
			std::printf("CAPTURE_FAILED %s: the editor does not attach\n", _scaleName.c_str());
			++g_failed;
			return;
		}
		g_rml = state.getUiRoot();
		pump(3.0);	// the renderer's first frames settle

		auto* rml = state.getUiRoot();
		auto* doc = state.getEditor() ? state.getEditor()->getDocument() : nullptr;
		const auto skin = clean(state.getCurrentSkin().displayName);
		const auto base = _dir + "/" + clean(GM_TEST_PRODUCT) + "-" + skin + "-" + _scaleName + "-";
		std::printf("WINDOW %s %dx%d logical, skin %dx%d, root scale %g\n", _scaleName.c_str(), size.width, size.height,
			state.getWidth(), state.getHeight(), static_cast<double>(state.getRootScale()));
		if (!rml || !doc)
		{
			std::printf("CAPTURE_FAILED %s: no editor\n", _scaleName.c_str());
			++g_failed;
		}
		else
		{
			for (const auto& [group, buttons] : tabButtons(doc))
			{
				for (const auto& [index, button] : buttons)
				{
					Rml::Dictionary none;
					button->DispatchEvent(Rml::EventId::Click, none);
					pump(2.5);
					const auto id = button->GetId().empty() ? std::to_string(index) : std::to_string(index) + "-" + clean(button->GetId());
					capture(*rml, base + clean(group) + "-" + id + "-" + _suffix + ".png");
				}
			}
		}
		g_rml = nullptr;
		window.detach();
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: %s <output folder> [suffix] [scale]\n", _argv[0]);
		return 2;
	}
	const std::string outDir = _argv[1];
	const std::string suffix = _argc > 2 ? _argv[2] : "noROM";
	juceRmlUi::Gl3OffscreenOptions options;
	options.scale = _argc > 3 ? std::atof(_argv[3]) : 1.0;
	juceRmlUi::setRenderBackendFactory([options] { return juceRmlUi::createGl3OffscreenBackend(options); });
	genericUI::MessageBox::setHeadless(true);

	namespace fs = std::filesystem;
	fs::create_directories(outDir);
	const auto root = fs::temp_directory_path() / ("pulpEditorCaptureOffscreen-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	const auto cfgPath = (root / "The Usual Suspects" / (std::string(GM_TEST_PRODUCT) + ".pulp") / "config" / (std::string(GM_TEST_PRODUCT) + ".xml")).string();
	{
		auto seed = jucePluginEditorLib::createConfigPulp(cfgPath);
		seed->setValue("disclaimerSeen", true);
		seed->saveIfNeeded();
	}

	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
		if (!processor)
			return 1;
		captureAll(*processor, outDir, "scale100", suffix);

		const auto rootScale = processor->getOrCreateEditorState().getRootScale();
		const auto native = rootScale > 0.0f ? static_cast<int>(std::lround(100.0 / rootScale)) : 100;
		if (native != 100)
		{
			processor->getConfig().setValue("scale", static_cast<double>(native));
			captureAll(*processor, outDir, "native" + std::to_string(native), suffix);
		}
		else
			std::printf("native scale is 100 %%: the scale100 captures are the native ones\n");
	}
	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%d written, %d failed\n", g_written, g_failed);
	return g_failed ? 1 : 0;
}
